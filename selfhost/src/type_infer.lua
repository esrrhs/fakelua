-- 纯 Lua 类型推断与数学/表结构特化分析。

package "type_infer"

-- ── Math/table specialization helpers (compact; under interp register limits) ──
local TI_INT, TI_FLOAT, TI_DYNAMIC = "INT", "FLOAT", "DYNAMIC"
local TI_MAX_MATH_PARAMS = 8

local function ti_is_num(t) return t == TI_INT or t == TI_FLOAT end
local function ti_merge(a, b)
    if a == nil then return b or TI_DYNAMIC end
    if b == nil then return a end
    if a == TI_DYNAMIC or b == TI_DYNAMIC then return TI_DYNAMIC end
    if a == b then return a end
    if (a == TI_INT and b == TI_FLOAT) or (a == TI_FLOAT and b == TI_INT) then return TI_FLOAT end
    return TI_DYNAMIC
end
local function ti_math_kind(bitmask, bit_index)
    if ((bitmask >> bit_index) & 1) ~= 0 then return TI_FLOAT end
    return TI_INT
end
local function ti_math_ctype(t) if t == TI_FLOAT then return "double" else return "int64_t" end end
local function ti_ret_ctype(t)
    if t == TI_INT then return "int64_t" end
    if t == TI_FLOAT then return "double" end
    return "CVar"
end
local function ti_spec_func_name(base, math_indices, bitmask)
    local name = base
    for i = 1, #math_indices do
        name = name .. "_" .. (ti_math_kind(bitmask, i - 1) == TI_FLOAT and "1" or "0")
    end
    return name
end
local function ti_box_native(expr, t)
    if t == TI_INT then return "(CVar){.type_ = VAR_INT, .data_.i = (int64_t)(" .. expr .. ")}" end
    return "(CVar){.type_ = VAR_FLOAT, .data_.f = (double)(" .. expr .. ")}"
end
local function ti_spec_string_field_cname(key)
    local out = {"_s_"}
    for i = 1, #key do
        local b = string.byte(key, i)
        if (b >= 48 and b <= 57) or (b >= 65 and b <= 90) or (b >= 97 and b <= 122) or b == 95 then
            out[#out + 1] = string.sub(key, i, i)
        else
            out[#out + 1] = "_"
        end
    end
    local s = table.concat(out)
    if #s == 3 then s = s .. "x" end
    return s
end
local function ti_field_desc(f)
    if f.key_kind == "string" then return "S_" .. f.key end
    if f.key_kind == "int" then return "I_" .. f.key end
    if f.key_kind == "bool" then return "B_" .. f.key end
    if f.key_kind == "float" then return "F_" .. f.key end
    return ""
end
local function ti_fnv1a64_hex(sig)
    -- FNV-1a 64 offset 0xcbf29ce484222325 as signed int64 (seed CompileCommon ComputeTableSpecName)
    local h = -3750763034362895579
    local prime = 1099511628211
    for i = 1, #sig do
        h = h ~ string.byte(sig, i)
        h = h * prime
    end
    local lo = h & 0xFFFFFFFF
    local hi = (h >> 32) & 0xFFFFFFFF
    return string.format("%08x%08x", hi, lo)
end
local function ti_compute_spec_name(fields)
    local descs = {}
    for i = 1, #fields do descs[i] = ti_field_desc(fields[i]) end
    table.sort(descs)
    return "flua_spec_" .. ti_fnv1a64_hex(table.concat(descs, "|"))
end
local function ti_is_float_text(text)
    if text == nil then return false end
    if string.find(text, "[eE.]") then return true end
    local p2 = string.sub(text, 1, 2)
    if p2 == "0x" or p2 == "0X" then return string.find(text, "[pP.]") ~= nil end
    return false
end
local function ti_uniquify_cnames(fields)
    local used = {}
    for i = 1, #fields do
        local base = fields[i].c_field_name or "_f"
        local cand, n = base, 0
        while used[cand] do n = n + 1; cand = base .. "_" .. tostring(n) end
        used[cand] = true
        fields[i].c_field_name = cand
    end
end

local function ti_build_ctor_fields(table_node)
    if table_node == nil or table_node.tag ~= "table" then return nil end
    local fields, seen, array_idx = {}, {}, 1
    for i = 1, #table_node.fields do
        local f = table_node.fields[i]
        local info = { type = TI_DYNAMIC }
        local desc
        if f.fieldname ~= nil then
            info.key, info.key_kind = f.fieldname, "string"
            info.c_field_name = ti_spec_string_field_cname(info.key)
            desc = "S_" .. info.key
        elseif f.key ~= nil then
            local k = f.key
            if k.tag == "string" then
                info.key = parser.decode_string_raw(k.raw)
                info.key_kind = "string"
                info.c_field_name = ti_spec_string_field_cname(info.key)
                desc = "S_" .. info.key
            elseif k.tag == "true" then
                info.key, info.key_kind, info.c_field_name, info.bool_value = "true", "bool", "_bool_true", true
                desc = "B_true"
            elseif k.tag == "false" then
                info.key, info.key_kind, info.c_field_name, info.bool_value = "false", "bool", "_bool_false", false
                desc = "B_false"
            elseif k.tag == "number" then
                if ti_is_float_text(k.text) then
                    info.key, info.key_kind, info.float_value = k.text, "float", tonumber(k.text)
                    info.c_field_name = "_float_" .. string.gsub(string.gsub(k.text, "-", "_"), "[^0-9A-Za-z_]", "_")
                    desc = "F_" .. info.key
                else
                    info.key, info.key_kind = k.text, "int"
                    info.int_value = math.tointeger(tonumber(k.text))
                    info.c_field_name = "_int_" .. string.gsub(k.text, "-", "_")
                    desc = "I_" .. info.key
end
            else
                return nil
            end
        else
            if f.value ~= nil and (f.value.tag == "call" or f.value.tag == "vararg") then return nil end
            info.key, info.key_kind, info.int_value = tostring(array_idx), "int", array_idx
            info.c_field_name = "_int_" .. info.key
            desc = "I_" .. info.key
            array_idx = array_idx + 1
        end
        if seen[desc] then
            error("duplicate key in table constructor at " .. tostring(table_node.line) .. ":" .. tostring(table_node.col))
        end
        seen[desc] = true
        fields[#fields + 1] = info
    end
    if #fields == 0 then return nil end
    ti_uniquify_cnames(fields)
    return fields
end

local function ti_binop_result(op, lt, rt)
    if not ti_is_num(lt) or not ti_is_num(rt) then return TI_DYNAMIC end
    if op == "/" or op == "^" then return TI_FLOAT end
    if op == "+" or op == "-" or op == "*" or op == "%" or op == "//" then
        if lt == TI_INT and rt == TI_INT then return TI_INT end
        return TI_FLOAT
    end
    if op == "&" or op == "|" or op == "~" or op == "<<" or op == ">>" then return TI_INT end
    return TI_DYNAMIC
end

-- Compact trial infer: only tracks named locals/params; records snap[node] for binops/unops/numbers/idents
local function ti_trial_infer(funcnode, assumed, snap)
    local scopes = {{}}
    local function enter() scopes[#scopes + 1] = {} end
    local function leave() scopes[#scopes] = nil end
    local function define(n, t) scopes[#scopes][n] = t end
    local function lookup(n)
        for si = #scopes, 1, -1 do if scopes[si][n] ~= nil then return scopes[si][n] end end
        return TI_DYNAMIC
    end
    local function update(n, t)
        for si = #scopes, 1, -1 do
            if scopes[si][n] ~= nil then scopes[si][n] = ti_merge(scopes[si][n], t); return scopes[si][n] end
        end
        return t
    end
    local infer_exp, infer_stmt
    infer_exp = function(node)
        if node == nil then return TI_DYNAMIC end
        local tag = node.tag
        local t = TI_DYNAMIC
        if tag == "number" then t = ti_is_float_text(node.text) and TI_FLOAT or TI_INT
        elseif tag == "paren" then t = infer_exp(node.inner)
        elseif tag == "ident" then
            local name = node.name
            if node.ref and node.ref.binding then name = node.ref.binding.name end
            t = assumed[name] or lookup(name)
        elseif tag == "unop" then
            local rt = infer_exp(node.e)
            if (node.op == "-" or node.op == "#") and ti_is_num(rt) then t = rt
            elseif node.op == "~" and ti_is_num(rt) then t = TI_INT end
        elseif tag == "binop" then
            local lt, rt = infer_exp(node.l), infer_exp(node.r)
            if node.op == "and" then t = rt
            elseif node.op == "or" then t = lt
            elseif node.op == "==" or node.op == "~=" or node.op == "<" or node.op == "<=" or node.op == ">" or node.op == ">=" or node.op == ".." then t = TI_DYNAMIC
            else t = ti_binop_result(node.op, lt, rt) end
        elseif tag == "field" then infer_exp(node.obj)
        elseif tag == "index" then infer_exp(node.obj); infer_exp(node.key)
        elseif tag == "call" then
            infer_exp(node.func)
            for i = 1, #node.args do infer_exp(node.args[i]) end
        end
        snap[node] = t
        return t
    end
    local function infer_block(stmts)
        enter()
        for i = 1, #stmts do infer_stmt(stmts[i]) end
        leave()
    end
    infer_stmt = function(stmt)
        if stmt == nil then return end
        local tag = stmt.tag
        if tag == "local" then
            for i = 1, #stmt.names do
                define(stmt.names[i], stmt.exps[i] and infer_exp(stmt.exps[i]) or TI_DYNAMIC)
            end
        elseif tag == "assign" then
            local vals = {}
            for i = 1, #stmt.exps do vals[i] = infer_exp(stmt.exps[i]) end
            for i = 1, #stmt.targets do
                local tgt = stmt.targets[i]
                if tgt.tag == "ident" then update(tgt.name, vals[i] or TI_DYNAMIC) else infer_exp(tgt) end
            end
        elseif tag == "callstmt" then infer_exp(stmt.call)
        elseif tag == "return" then for i = 1, #stmt.exps do infer_exp(stmt.exps[i]) end
        elseif tag == "if" then
            for i = 1, #stmt.clauses do
                infer_exp(stmt.clauses[i].cond); infer_block(stmt.clauses[i].block)
            end
            if stmt.else_block then infer_block(stmt.else_block) end
        elseif tag == "while" then infer_exp(stmt.cond); infer_block(stmt.block)
        elseif tag == "repeat" then
            enter(); for i = 1, #stmt.block do infer_stmt(stmt.block[i]) end; infer_exp(stmt.cond); leave()
        elseif tag == "do" then infer_block(stmt.block)
        elseif tag == "fornum" then
            infer_exp(stmt.init); infer_exp(stmt.limit)
            if stmt.step then infer_exp(stmt.step) end
            enter(); define(stmt.var, TI_INT)
            for i = 1, #stmt.block do infer_stmt(stmt.block[i]) end; leave()
        elseif tag == "forin" then
            for i = 1, #stmt.exps do infer_exp(stmt.exps[i]) end
            enter(); for i = 1, #stmt.names do define(stmt.names[i], TI_DYNAMIC) end
            for i = 1, #stmt.block do infer_stmt(stmt.block[i]) end; leave()
        elseif tag == "localfunc" then define(stmt.name, TI_DYNAMIC)
        end
    end
    enter()
    for name, t in pairs(assumed) do define(name, t) end
    for i = 1, #funcnode.params do define(funcnode.params[i], assumed[funcnode.params[i]] or TI_DYNAMIC) end
    infer_block(funcnode.block)
    leave()
end

local function ti_walk_stmts_nodes(stmts, fn)
    local function walk(node)
        if node == nil then return end
        fn(node)
        local tag = node.tag
        if tag == "binop" then walk(node.l); walk(node.r)
        elseif tag == "unop" then walk(node.e)
        elseif tag == "paren" then walk(node.inner)
        elseif tag == "field" then walk(node.obj)
        elseif tag == "index" then walk(node.obj); walk(node.key)
        elseif tag == "call" then walk(node.func); for i = 1, #node.args do walk(node.args[i]) end
        end
    end
    for i = 1, #stmts do
        local s = stmts[i]
        local tag = s.tag
        if tag == "local" then for j = 1, #s.exps do walk(s.exps[j]) end
        elseif tag == "assign" then
            for j = 1, #s.targets do walk(s.targets[j]) end
            for j = 1, #s.exps do walk(s.exps[j]) end
        elseif tag == "callstmt" then walk(s.call)
        elseif tag == "return" then for j = 1, #s.exps do walk(s.exps[j]) end
        elseif tag == "if" then
            for j = 1, #s.clauses do walk(s.clauses[j].cond); ti_walk_stmts_nodes(s.clauses[j].block, fn) end
            if s.else_block then ti_walk_stmts_nodes(s.else_block, fn) end
        elseif tag == "while" then walk(s.cond); ti_walk_stmts_nodes(s.block, fn)
        elseif tag == "repeat" then ti_walk_stmts_nodes(s.block, fn); walk(s.cond)
        elseif tag == "do" then ti_walk_stmts_nodes(s.block, fn)
        elseif tag == "fornum" then
            walk(s.from); walk(s.to); if s.step then walk(s.step) end
            ti_walk_stmts_nodes(s.block, fn)
        elseif tag == "forin" then
            for j = 1, #s.exps do walk(s.exps[j]) end
            ti_walk_stmts_nodes(s.block, fn)
        end
    end
end

local function ti_check_arith_changes(typed_map, compare_map, funcnode)
    local found = false
    ti_walk_stmts_nodes(funcnode.block, function(node)
        if found then return end
        if node.tag == "binop" then
            local op = node.op
            if op == "+" or op == "-" or op == "*" or op == "/" or op == "//" or op == "%" or op == "^"
                or op == "&" or op == "|" or op == "~" or op == "<<" or op == ">>"
                or op == "<" or op == "<=" or op == ">" or op == ">=" or op == "==" or op == "~=" then
                local tt, ct = typed_map[node], compare_map[node]
                if ti_is_num(tt) and not ti_is_num(ct) then found = true end
            end
        elseif node.tag == "unop" and (node.op == "-" or node.op == "~") then
            if ti_is_num(typed_map[node]) and not ti_is_num(compare_map[node]) then found = true end
        end
    end)
    return found
end

local function ti_is_eligible_math(funcnode)
    local function check(stmts)
        for i = 1, #stmts do
            local s = stmts[i]
            if s.tag == "return" then
                if #s.exps > 1 then return false end
                if #s.exps == 1 and s.exps[1].tag == "vararg" then return false end
            elseif s.tag == "if" then
                for j = 1, #s.clauses do if not check(s.clauses[j].block) then return false end end
                if s.else_block and not check(s.else_block) then return false end
            elseif s.tag == "while" or s.tag == "repeat" or s.tag == "do" or s.tag == "fornum" or s.tag == "forin" then
                if s.block and not check(s.block) then return false end
            end
        end
        return true
    end
    return check(funcnode.block)
end

local function ti_find_math_indices(funcnode, param_names)
    local baseline, all_int = {}, {}
    local assumed_dyn, assumed_int = {}, {}
    for i = 1, #param_names do
        assumed_dyn[param_names[i]] = TI_DYNAMIC
        assumed_int[param_names[i]] = TI_INT
    end
    ti_trial_infer(funcnode, assumed_dyn, baseline)
    ti_trial_infer(funcnode, assumed_int, all_int)
    if not ti_check_arith_changes(all_int, baseline, funcnode) then return {} end
    local math_indices = {}
    for i = 1, #param_names do
        local without = {}
        for j = 1, #param_names do
            without[param_names[j]] = (j == i) and TI_DYNAMIC or TI_INT
        end
        local without_map = {}
        ti_trial_infer(funcnode, without, without_map)
        if ti_check_arith_changes(all_int, without_map, funcnode) then
            math_indices[#math_indices + 1] = i - 1
        end
    end
    return math_indices
end

local function ti_infer_return_type(funcnode, snap)
    local ret = nil
    local function scan(stmts)
        for i = 1, #stmts do
            local s = stmts[i]
            if s.tag == "return" then
                ret = ti_merge(ret, (#s.exps == 0) and TI_DYNAMIC or (snap[s.exps[1]] or TI_DYNAMIC))
            elseif s.tag == "if" then
                for j = 1, #s.clauses do scan(s.clauses[j].block) end
                if s.else_block then scan(s.else_block) end
            elseif s.tag == "while" or s.tag == "repeat" or s.tag == "do" or s.tag == "fornum" or s.tag == "forin" then
                if s.block then scan(s.block) end
            end
        end
    end
    scan(funcnode.block)
    return ret or TI_DYNAMIC
end

function infer_specializations(chunk, resolved)
    local ir = { math_by_cname = {}, table_spec_infos = {}, spec_type_metadata = {} }
    local function register_table(node)
        local ok, fields = pcall(ti_build_ctor_fields, node)
        if not ok then error(fields) end
        if fields == nil then return end
        local name = ti_compute_spec_name(fields)
        ir.table_spec_infos[node] = { fields = fields, can_specialize = true, spec_name = name }
        if ir.spec_type_metadata[name] == nil then
            local meta_fields = {}
            for i = 1, #fields do
                meta_fields[i] = {
                    key = fields[i].key, key_kind = fields[i].key_kind,
                    c_field_name = fields[i].c_field_name,
                    int_value = fields[i].int_value, float_value = fields[i].float_value,
                    bool_value = fields[i].bool_value,
                }
            end
            table.sort(meta_fields, function(a, b) return parser.str_less(ti_field_desc(a), ti_field_desc(b)) end)
            ti_uniquify_cnames(meta_fields)
            local meta = {
                name = name, fields = meta_fields,
                has_string_keys = false, has_int_keys = false, has_float_keys = false, has_bool_keys = false,
                c_field_names = {}, field_indices = {},
            }
            for i = 1, #meta_fields do
                local f = meta_fields[i]
                local d = ti_field_desc(f)
                meta.c_field_names[d] = f.c_field_name
                meta.field_indices[d] = i - 1
                if f.key_kind == "string" then meta.has_string_keys = true end
                if f.key_kind == "int" then meta.has_int_keys = true end
                if f.key_kind == "float" then meta.has_float_keys = true end
                if f.key_kind == "bool" then meta.has_bool_keys = true end
            end
            ir.spec_type_metadata[name] = meta
        end
        local meta = ir.spec_type_metadata[name]
        for i = 1, #fields do
            local d = ti_field_desc(fields[i])
            fields[i].c_field_name = meta.c_field_names[d]
            fields[i].field_index = meta.field_indices[d]
        end
    end
    local function visit_exp(node)
        if node == nil then return end
        if node.tag == "table" then register_table(node) end
        local tag = node.tag
        if tag == "binop" then visit_exp(node.l); visit_exp(node.r)
        elseif tag == "unop" then visit_exp(node.e)
        elseif tag == "paren" then visit_exp(node.inner)
        elseif tag == "field" then visit_exp(node.obj)
        elseif tag == "index" then visit_exp(node.obj); visit_exp(node.key)
        elseif tag == "call" then
            visit_exp(node.func)
            for i = 1, #node.args do visit_exp(node.args[i]) end
        elseif tag == "table" then
            for i = 1, #node.fields do
                if node.fields[i].key then visit_exp(node.fields[i].key) end
                visit_exp(node.fields[i].value)
            end
        end
    end
    local function visit_stmts(stmts)
        if stmts == nil then return end
        for i = 1, #stmts do
            local s = stmts[i]
            local tag = s.tag
            if tag == "local" then
                local exps = s.exps or {}
                for j = 1, #exps do visit_exp(exps[j]) end
            elseif tag == "assign" then
                local targets = s.targets or {}
                local exps = s.exps or {}
                for j = 1, #targets do visit_exp(targets[j]) end
                for j = 1, #exps do visit_exp(exps[j]) end
            elseif tag == "callstmt" then visit_exp(s.call)
            elseif tag == "return" then
                local exps = s.exps or {}
                for j = 1, #exps do visit_exp(exps[j]) end
            elseif tag == "if" then
                for j = 1, #s.clauses do
                    visit_exp(s.clauses[j].cond); visit_stmts(s.clauses[j].block)
end
                if s.else_block then visit_stmts(s.else_block) end
            elseif tag == "while" then visit_exp(s.cond); visit_stmts(s.block)
            elseif tag == "repeat" then visit_stmts(s.block); visit_exp(s.cond)
            elseif tag == "do" then visit_stmts(s.block)
            elseif tag == "fornum" then
                visit_exp(s.from); visit_exp(s.to)
                if s.step then visit_exp(s.step) end
                visit_stmts(s.block)
            elseif tag == "forin" then
                for j = 1, #s.exps do visit_exp(s.exps[j]) end
                visit_stmts(s.block)
            elseif tag == "localfunc" or tag == "funcdef" then
                if s.func then visit_stmts(s.func.block) end
            end
        end
    end
    visit_stmts(chunk.stmts)
    for i = 1, #resolved.all_funcs do visit_stmts(resolved.all_funcs[i].block) end
    for i = 1, #resolved.all_funcs do
        local f = resolved.all_funcs[i]
        if f.info and f.info.ctx and f.info.ctx.parent and f.info.ctx.parent.is_chunk and (not f.vararg) and ti_is_eligible_math(f) then
            local param_names = {}
            for j = 1, #f.params do param_names[j] = f.params[j] end
            if f.info.params and #f.info.params == #f.params then
                for j = 1, #f.info.params do param_names[j] = f.info.params[j].name end
            end
            local math_indices = ti_find_math_indices(f, param_names)
            if #math_indices > 0 and #math_indices <= TI_MAX_MATH_PARAMS then
                local ret_types = {}
                local nspecs = 1 << #math_indices
                for bitmask = 0, nspecs - 1 do
                    local assumed = {}
                    for j = 1, #param_names do
                        local found = nil
                        for k = 1, #math_indices do
                            if math_indices[k] == (j - 1) then found = k - 1; break end
                        end
                        assumed[param_names[j]] = (found ~= nil) and ti_math_kind(bitmask, found) or TI_DYNAMIC
                    end
                    local snap = {}
                    ti_trial_infer(f, assumed, snap)
                    ret_types[bitmask] = ti_infer_return_type(f, snap)
end
                ir.math_by_cname[f.cname] = {
                    indices = math_indices,
                    param_names = param_names,
                    ret_types = ret_types,
                    funcnode = f,
                }
            end
        end
    end
    return ir
end

function math_kind(bitmask, bit_index)
    return ti_math_kind(bitmask, bit_index)
end

function math_ctype(t)
    return ti_math_ctype(t)
end

function ret_ctype(t)
    return ti_ret_ctype(t)
end

function spec_func_name(base, math_indices, bitmask)
    return ti_spec_func_name(base, math_indices, bitmask)
end

function box_native(expr, t)
    return ti_box_native(expr, t)
end
