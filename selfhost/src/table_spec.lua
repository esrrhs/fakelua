-- 表结构特化分析（形状合并 + 元数据 + 流敏感变量特化标注）。

package "table_spec"

local function format_double_lit(d)
    if d ~= d then return "((float)(0.0 / 0.0))" end
    if d == math.huge then return "(1.0 / 0.0)" end
    if d == -math.huge then return "(-(1.0 / 0.0))" end
    local s = string.format("%.17g", d)
    if string.find(s, ".", 1, true) == nil and string.find(s, "e", 1, true) == nil and string.find(s, "E", 1, true) == nil then
        s = s .. ".0"
    end
    return s
end

local function is_float_syntax(node)
    if node == nil then return false end
    if node.tag == "number" then
        local text = node.text
        if string.find(text, "[eE.]") then return true end
        local p2 = string.sub(text, 1, 2)
        if p2 == "0x" or p2 == "0X" then return string.find(text, "[pP.]") ~= nil end
        return false
    elseif node.tag == "unop" and node.op == "-" then
        return is_float_syntax(node.e)
    end
    return false
end

local function classify_lua_number_key(text)
    if text == nil or text == "" then return nil end
    local v = tonumber(text)
    if v == nil then return nil end
    if math.type(v) == "integer" then
        return { kind = "int", int_value = v, float_value = 0.0, canonical = tostring(v) }
    end
    if v ~= v or v == math.huge or v == -math.huge then return nil end
    local iv = math.tointeger(v)
    if iv ~= nil then
        return { kind = "int", int_value = iv, float_value = 0.0, canonical = tostring(iv) }
    end
    return { kind = "float", int_value = 0, float_value = v, canonical = format_double_lit(v) }
end

function classify_const_number(node)
    if node == nil then return nil end
    if node.tag == "number" then
        return classify_lua_number_key(node.text)
    elseif node.tag == "unop" and node.op == "-" then
        local inner = classify_const_number(node.e)
        if inner == nil then return nil end
        if inner.kind == "int" then
            if inner.int_value == math.mininteger then
                local fv = -(-9223372036854775808.0)
                return { kind = "float", int_value = 0, float_value = fv, canonical = format_double_lit(fv) }
            end
            local nv = -inner.int_value
            return { kind = "int", int_value = nv, float_value = 0.0, canonical = tostring(nv) }
        else
            local fv = -inner.float_value
            if fv == -9223372036854775808.0 then
                return { kind = "int", int_value = math.mininteger, float_value = 0.0, canonical = tostring(math.mininteger) }
            end
            return { kind = "float", int_value = 0, float_value = fv, canonical = format_double_lit(fv) }
        end
    end
    return nil
end

function const_number_is_int_value(info, node)
    if info == nil or info.kind ~= "int" or is_float_syntax(node) then return false end
    return true
end

function const_number_to_double(info, node)
    local d = (info.kind == "int") and (info.int_value * 1.0) or info.float_value
    if d == 0.0 and is_float_syntax(node) then
        local minuses = 0
        local cur = node
        while cur ~= nil and cur.tag == "unop" and cur.op == "-" do
            minuses = minuses + 1
            cur = cur.e
        end
        if (minuses % 2) ~= 0 then return -0.0 end
        return 0.0
    end
    return d
end

local function spec_string_field_cname(key)
    local out = { "_s_" }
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

function field_desc(f)
    if f.key_kind == "string" then return "S_" .. f.key end
    if f.key_kind == "int" then return "I_" .. f.key end
    if f.key_kind == "bool" then return "B_" .. f.key end
    if f.key_kind == "float" then return "F_" .. f.key end
    return ""
end

local function fnv1a64_hex(sig)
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

function compute_spec_name(fields)
    local descs = {}
    for i = 1, #fields do descs[i] = field_desc(fields[i]) end
    table.sort(descs)
    return "flua_spec_" .. fnv1a64_hex(table.concat(descs, "|"))
end

local function uniquify_cnames(fields)
    local used = {}
    for i = 1, #fields do
        local base = fields[i].c_field_name or "_f"
        local cand, n = base, 0
        while used[cand] do
            n = n + 1
            cand = base .. "_" .. tostring(n)
        end
        used[cand] = true
        fields[i].c_field_name = cand
    end
end

function classify_literal_key(node)
    if node == nil then return nil end
    if node.tag == "paren" then return classify_literal_key(node.e) end
    if node.tag == "string" then
        local k = parser.decode_string_raw(node.raw)
        return { kind = "string", key = k, repr = k, desc = "S_" .. k }
    elseif node.tag == "true" then
        return { kind = "bool", key = "true", repr = "true", bool_value = true, desc = "B_true" }
    elseif node.tag == "false" then
        return { kind = "bool", key = "false", repr = "false", bool_value = false, desc = "B_false" }
    else
        local nk = classify_const_number(node)
        if nk == nil then return nil end
        if nk.kind == "int" then
            return { kind = "int", key = nk.canonical, repr = nk.canonical, int_value = nk.int_value, desc = "I_" .. nk.canonical }
        else
            return { kind = "float", key = nk.canonical, repr = nk.canonical, float_value = nk.float_value, desc = "F_" .. nk.canonical }
        end
    end
end

local function build_ctor_fields(table_node)
    if table_node == nil or table_node.tag ~= "table" then return nil end
    local fields, seen, array_idx = {}, {}, 1
    for i = 1, #table_node.fields do
        local f = table_node.fields[i]
        local info = { type = "DYNAMIC", optional = false }
        local desc
        if f.fieldname ~= nil then
            info.key, info.key_kind = f.fieldname, "string"
            info.c_field_name = spec_string_field_cname(info.key)
            desc = "S_" .. info.key
        elseif f.key == nil then
            if f.value.tag == "call" or f.value.tag == "vararg" then return nil end
            info.key, info.key_kind, info.int_value = tostring(array_idx), "int", array_idx
            info.c_field_name = "_int_" .. info.key
            desc = "I_" .. info.key
            array_idx = array_idx + 1
        else
            local lk = classify_literal_key(f.key)
            if lk == nil then return nil end
            info.key, info.key_kind = lk.key, lk.kind
            desc = lk.desc
            if lk.kind == "string" then
                info.c_field_name = spec_string_field_cname(lk.key)
            elseif lk.kind == "bool" then
                info.bool_value = lk.bool_value
                info.c_field_name = lk.bool_value and "_bool_true" or "_bool_false"
            elseif lk.kind == "int" then
                info.int_value = lk.int_value
                info.c_field_name = "_int_" .. string.gsub(lk.key, "-", "_")
            else
                info.float_value = lk.float_value
                local san = string.gsub(lk.key, "[%.%-%+]", "_")
                info.c_field_name = "_float_" .. san
            end
        end
        if seen[desc] then return nil end
        seen[desc] = true
        fields[#fields + 1] = info
    end
    if #fields == 0 then return nil end
    uniquify_cnames(fields)
    return fields
end

local function clone_field(f)
    return {
        key = f.key,
        type = f.type,
        key_kind = f.key_kind,
        c_field_name = f.c_field_name,
        int_value = f.int_value,
        bool_value = f.bool_value,
        float_value = f.float_value,
        optional = f.optional,
    }
end

local function merge_fields_into(dst, src)
    local existing = {}
    for i = 1, #dst do existing[field_desc(dst[i])] = true end
    for i = 1, #src do
        local d = field_desc(src[i])
        if not existing[d] then
            existing[d] = true
            dst[#dst + 1] = clone_field(src[i])
        end
    end
end

local function unwrap_table_exp(exp)
    while exp ~= nil and exp.tag == "paren" do exp = exp.e end
    if exp ~= nil and exp.tag == "table" then return exp end
    return nil
end

local function analyze_table_shapes(chunk, ir)
    local ctor_own = {}
    local ctor_list = {}
    local frames = {}
    local frame_stack = {}
    local pending = {}

    local function push_frame()
        local idx = #frames + 1
        frames[idx] = { ctor_target = {}, var_fields = {} }
        frame_stack[#frame_stack + 1] = idx
    end
    local function pop_frame()
        if #frame_stack > 1 then frame_stack[#frame_stack] = nil end
    end
    local function record_ctor(tn)
        if tn == nil or tn.tag ~= "table" then return nil end
        if ctor_own[tn] ~= nil then return tn end
        local own = build_ctor_fields(tn)
        if own == nil then return nil end
        ctor_own[tn] = own
        ctor_list[#ctor_list + 1] = tn
        return tn
    end

    push_frame()

    local walk_exp, walk_stmts
    walk_exp = function(e)
        if e == nil then return end
        local t = e.tag
        if t == "table" then
            record_ctor(e)
            for i = 1, #e.fields do
                walk_exp(e.fields[i].key)
                walk_exp(e.fields[i].value)
            end
        elseif t == "func" then
            push_frame()
            walk_stmts(e.block)
            pop_frame()
        elseif t == "binop" then
            walk_exp(e.l); walk_exp(e.r)
        elseif t == "unop" or t == "paren" then
            walk_exp(e.e)
        elseif t == "field" then
            walk_exp(e.obj)
        elseif t == "index" then
            walk_exp(e.obj); walk_exp(e.key)
        elseif t == "call" then
            walk_exp(e.func)
            for i = 1, #e.args do walk_exp(e.args[i]) end
        end
    end
    walk_stmts = function(stmts)
        if stmts == nil then return end
        for i = 1, #stmts do
            local st = stmts[i]
            local tag = st.tag
            if tag == "local" then
                for j = 1, #st.exps do walk_exp(st.exps[j]) end
                local fi = frame_stack[#frame_stack]
                for j = 1, #st.names do
                    if j <= #st.exps then
                        pending[#pending + 1] = { var = st.names[j], exp = st.exps[j], fi = fi }
                    end
                end
            elseif tag == "assign" then
                for j = 1, #st.exps do walk_exp(st.exps[j]) end
                for j = 1, #st.targets do
                    local tg = st.targets[j]
                    if tg.tag == "field" then walk_exp(tg.obj)
                    elseif tg.tag == "index" then walk_exp(tg.obj); walk_exp(tg.key) end
                end
                local fi = frame_stack[#frame_stack]
                for j = 1, #st.targets do
                    local tg = st.targets[j]
                    if tg.tag == "ident" and j <= #st.exps then
                        pending[#pending + 1] = { var = tg.name, exp = st.exps[j], fi = fi }
                    end
                end
            elseif tag == "localfunc" or tag == "funcdef" then
                push_frame()
                walk_stmts(st.func.block)
                pop_frame()
            elseif tag == "callstmt" then
                walk_exp(st.call)
            elseif tag == "return" then
                for j = 1, #st.exps do walk_exp(st.exps[j]) end
            elseif tag == "do" then
                walk_stmts(st.block)
            elseif tag == "if" then
                for j = 1, #st.clauses do
                    walk_exp(st.clauses[j].cond)
                    walk_stmts(st.clauses[j].block)
                end
                walk_stmts(st.else_block)
            elseif tag == "while" or tag == "repeat" then
                walk_exp(st.cond); walk_stmts(st.block)
            elseif tag == "fornum" then
                walk_exp(st.init); walk_exp(st.limit); walk_exp(st.step); walk_stmts(st.block)
            elseif tag == "forin" then
                for j = 1, #st.exps do walk_exp(st.exps[j]) end
                walk_stmts(st.block)
            end
        end
    end
    walk_stmts(chunk.stmts)

    for i = 1, #pending do
        local p = pending[i]
        local tn = unwrap_table_exp(p.exp)
        if tn ~= nil and ctor_own[tn] ~= nil then
            local fr = frames[p.fi]
            fr.ctor_target[tn] = p.var
            if fr.var_fields[p.var] == nil then fr.var_fields[p.var] = {} end
            merge_fields_into(fr.var_fields[p.var], ctor_own[tn])
        end
    end
    for i = 1, #frames do
        for _, flist in pairs(frames[i].var_fields) do
            -- Reset base c_field_name before post-merge uniquify
            for j = 1, #flist do
                local f = flist[j]
                if f.key_kind == "string" then f.c_field_name = spec_string_field_cname(f.key)
                elseif f.key_kind == "bool" then f.c_field_name = f.bool_value and "_bool_true" or "_bool_false"
                elseif f.key_kind == "int" then f.c_field_name = "_int_" .. string.gsub(f.key, "-", "_")
                else f.c_field_name = "_float_" .. string.gsub(f.key, "[%.%-%+]", "_") end
            end
            uniquify_cnames(flist)
        end
    end

    for i = 1, #ctor_list do
        local tn = ctor_list[i]
        local own = ctor_own[tn]
        local own_descs = {}
        for j = 1, #own do own_descs[field_desc(own[j])] = true end
        local merged = nil
        for fi = 1, #frames do
            local tv = frames[fi].ctor_target[tn]
            if tv ~= nil then merged = frames[fi].var_fields[tv]; break end
        end
        local fields = {}
        if merged ~= nil then
            for j = 1, #merged do
                local cf = clone_field(merged[j])
                cf.optional = not own_descs[field_desc(cf)]
                fields[#fields + 1] = cf
            end
        else
            for j = 1, #own do
                local cf = clone_field(own[j])
                cf.optional = false
                fields[#fields + 1] = cf
            end
        end
        local sn = compute_spec_name(fields)
        ir.table_spec_infos[tn] = { fields = fields, can_specialize = true, spec_name = sn }
        if ir.spec_type_metadata[sn] == nil then
            local meta = {
                name = sn,
                fields = fields,
                has_string_keys = false,
                has_int_keys = false,
                has_float_keys = false,
                has_bool_keys = false,
                field_by_desc = {},
                idx_by_desc = {},
            }
            for j = 1, #fields do
                local f = fields[j]
                local d = field_desc(f)
                meta.field_by_desc[d] = f
                meta.idx_by_desc[d] = j - 1
                if f.key_kind == "string" then meta.has_string_keys = true
                elseif f.key_kind == "int" then meta.has_int_keys = true
                elseif f.key_kind == "float" then meta.has_float_keys = true
                elseif f.key_kind == "bool" then meta.has_bool_keys = true end
            end
            ir.spec_type_metadata[sn] = meta
        end
    end
end

-- ── 流敏感前向分析（ComputeVarSpecAnnotations） ──

local function copy_map(m)
    local out = {}
    for k, v in pairs(m) do out[k] = v end
    return out
end

local function clone_flow(st)
    return { loc = copy_map(st.loc), glob = copy_map(st.glob) }
end

local function lookup_spec(st, name)
    if name == nil or name == "" then return "" end
    local lv = st.loc[name]
    if lv ~= nil then return lv end
    local gv = st.glob[name]
    if gv ~= nil then return gv end
    return ""
end

local function unwrap_ident_name(exp)
    while exp ~= nil and exp.tag == "paren" do exp = exp.e end
    if exp ~= nil and exp.tag == "ident" then return exp.name, exp end
    return nil, nil
end

local function spec_from_rhs(exp, st, ir)
    if exp == nil then return "" end
    local tn = unwrap_table_exp(exp)
    if tn ~= nil then
        local info = ir.table_spec_infos[tn]
        if info ~= nil and info.can_specialize and #info.fields > 0 then
            return info.spec_name
        end
        return ""
    end
    local vname = unwrap_ident_name(exp)
    if vname ~= nil then
        return lookup_spec(st, vname)
    end
    return ""
end

local function join_flow_states(branches, out)
    if #branches == 0 then return end
    local first = branches[1]
    local new_loc = {}
    for k, v in pairs(first.loc) do
        if v ~= "" then
            local ok = true
            for i = 2, #branches do
                if branches[i].loc[k] ~= v then ok = false; break end
            end
            if ok then new_loc[k] = v end
        end
    end
    local new_glob = {}
    for k, v in pairs(first.glob) do
        if v ~= "" then
            local ok = true
            for i = 2, #branches do
                if branches[i].glob[k] ~= v then ok = false; break end
            end
            if ok then new_glob[k] = v end
        end
    end
    out.loc = new_loc
    out.glob = new_glob
end

local function compute_var_spec_annotations(chunk, ir)
    local global_specs = {}

    local function flow_func(stmts, init_glob, is_chunk)
        local st = { loc = {}, glob = copy_map(init_glob) }
        local ann = ir.var_spec_annotations

        local annotate_exp, flow_block, flow_stmt

        local function record_var_access(obj)
            local vname, vnode = unwrap_ident_name(obj)
            if vname ~= nil and vnode ~= nil then
                local sp = lookup_spec(st, vname)
                if sp ~= "" then
                    ann[vnode] = sp
                else
                    ann[vnode] = nil
                end
            end
        end

        local function invalidate_var(name)
            if is_chunk then
                st.glob[name] = ""
            else
                if st.loc[name] ~= nil then st.loc[name] = "" end
            end
        end

        local function collect_assigned_vars(bl, out)
            if bl == nil then return end
            for i = 1, #bl do
                local s = bl[i]
                local tag = s.tag
                if tag == "assign" then
                    for j = 1, #s.targets do
                        local tg = s.targets[j]
                        if tg.tag == "ident" then
                            out[tg.name] = true
                        elseif tg.tag == "index" or tg.tag == "field" then
                            local vn = unwrap_ident_name(tg.obj)
                            if vn ~= nil then
                                -- Only invalidate on dynamic key write or unknown field write
                                local lk = (tg.tag == "field") and { desc = "S_" .. tg.name } or classify_literal_key(tg.key)
                                if lk == nil then
                                    out[vn] = true
                                else
                                    local sp = lookup_spec(st, vn)
                                    local meta = (sp ~= "") and ir.spec_type_metadata[sp] or nil
                                    if meta == nil or meta.field_by_desc[lk.desc] == nil then
                                        out[vn] = true
                                    end
                                end
                            end
                        end
                    end
                elseif tag == "do" then
                    collect_assigned_vars(s.block, out)
                elseif tag == "if" then
                    for j = 1, #s.clauses do collect_assigned_vars(s.clauses[j].block, out) end
                    collect_assigned_vars(s.else_block, out)
                elseif tag == "while" or tag == "repeat" or tag == "fornum" or tag == "forin" then
                    collect_assigned_vars(s.block, out)
                end
            end
        end

        annotate_exp = function(e)
            if e == nil then return end
            local t = e.tag
            if t == "field" then
                annotate_exp(e.obj)
                record_var_access(e.obj)
            elseif t == "index" then
                annotate_exp(e.obj)
                annotate_exp(e.key)
                record_var_access(e.obj)
            elseif t == "binop" then
                annotate_exp(e.l); annotate_exp(e.r)
            elseif t == "unop" or t == "paren" then
                annotate_exp(e.e)
            elseif t == "table" then
                for i = 1, #e.fields do
                    annotate_exp(e.fields[i].key)
                    annotate_exp(e.fields[i].value)
                end
            elseif t == "call" then
                annotate_exp(e.func)
                for i = 1, #e.args do annotate_exp(e.args[i]) end
            elseif t == "func" then
                flow_func(e.block, st.glob, false)
            end
        end

        flow_block = function(bl, new_scope)
            if bl == nil then return false end
            local saved = nil
            if new_scope then saved = copy_map(st.loc) end
            local terminated = false
            for i = 1, #bl do
                if flow_stmt(bl[i]) then
                    terminated = true
                    break
                end
            end
            if new_scope then
                -- Propagate updates to outer locals, drop inner-only locals
                local next_loc = {}
                for k, _ in pairs(saved) do
                    next_loc[k] = st.loc[k]
                end
                st.loc = next_loc
            end
            return terminated
        end

        flow_stmt = function(s)
            local tag = s.tag
            if tag == "local" then
                local rhs_specs = {}
                local last_exp = s.exps[#s.exps]
                local last_expand = last_exp ~= nil and (last_exp.tag == "call" or last_exp.tag == "vararg")
                for i = 1, #s.exps do annotate_exp(s.exps[i]) end
                for i = 1, #s.names do
                    if i <= #s.exps and not (i == #s.exps and #s.names > #s.exps and last_expand) then
                        rhs_specs[i] = spec_from_rhs(s.exps[i], st, ir)
                    else
                        rhs_specs[i] = ""
                    end
                end
                for i = 1, #s.names do
                    if is_chunk then
                        st.glob[s.names[i]] = rhs_specs[i]
                    else
                        st.loc[s.names[i]] = rhs_specs[i]
                    end
                end
                return false
            elseif tag == "assign" then
                local last_exp = s.exps[#s.exps]
                local last_expand = last_exp ~= nil and (last_exp.tag == "call" or last_exp.tag == "vararg")
                for i = 1, #s.exps do annotate_exp(s.exps[i]) end
                local rhs_specs = {}
                for i = 1, #s.targets do
                    if i <= #s.exps and not (i == #s.exps and #s.targets > #s.exps and last_expand) then
                        rhs_specs[i] = spec_from_rhs(s.exps[i], st, ir)
                    else
                        rhs_specs[i] = ""
                    end
                end
                for i = 1, #s.targets do
                    local tg = s.targets[i]
                    if tg.tag == "ident" then
                        if is_chunk then
                            st.glob[tg.name] = rhs_specs[i]
                        else
                            st.loc[tg.name] = rhs_specs[i]
                        end
                    elseif tg.tag == "field" then
                        annotate_exp(tg.obj)
                        record_var_access(tg.obj)
                    elseif tg.tag == "index" then
                        annotate_exp(tg.obj)
                        annotate_exp(tg.key)
                        record_var_access(tg.obj)
                    end
                end
                return false
            elseif tag == "localfunc" then
                if is_chunk then st.glob[s.name] = "" else st.loc[s.name] = "" end
                flow_func(s.func.block, st.glob, false)
                return false
            elseif tag == "funcdef" then
                flow_func(s.func.block, st.glob, false)
                return false
            elseif tag == "callstmt" then
                annotate_exp(s.call)
                return false
            elseif tag == "return" then
                for i = 1, #s.exps do annotate_exp(s.exps[i]) end
                return true
            elseif tag == "break" or tag == "continue" or tag == "goto" then
                return true
            elseif tag == "do" then
                return flow_block(s.block, true)
            elseif tag == "if" then
                local branches = {}
                local cur_st = clone_flow(st)
                for i = 1, #s.clauses do
                    st = clone_flow(cur_st)
                    annotate_exp(s.clauses[i].cond)
                    cur_st = clone_flow(st)
                    local term = flow_block(s.clauses[i].block, true)
                    if not term then branches[#branches + 1] = clone_flow(st) end
                end
                if s.else_block ~= nil then
                    st = clone_flow(cur_st)
                    local term = flow_block(s.else_block, true)
                    if not term then branches[#branches + 1] = clone_flow(st) end
                else
                    branches[#branches + 1] = clone_flow(cur_st)
                end
                if #branches > 0 then
                    join_flow_states(branches, st)
                    return false
                end
                return true
            elseif tag == "while" or tag == "repeat" or tag == "fornum" or tag == "forin" then
                local mod = {}
                collect_assigned_vars(s.block, mod)
                for k, _ in pairs(mod) do invalidate_var(k) end
                if tag == "while" then
                    annotate_exp(s.cond)
                    flow_block(s.block, true)
                elseif tag == "repeat" then
                    local saved = copy_map(st.loc)
                    flow_block(s.block, false)
                    annotate_exp(s.cond)
                    local next_loc = {}
                    for k, _ in pairs(saved) do next_loc[k] = st.loc[k] end
                    st.loc = next_loc
                elseif tag == "fornum" then
                    annotate_exp(s.init); annotate_exp(s.limit); annotate_exp(s.step)
                    local saved = copy_map(st.loc)
                    st.loc[s.var] = ""
                    flow_block(s.block, false)
                    local next_loc = {}
                    for k, _ in pairs(saved) do next_loc[k] = st.loc[k] end
                    st.loc = next_loc
                else
                    for j = 1, #s.exps do annotate_exp(s.exps[j]) end
                    local saved = copy_map(st.loc)
                    for j = 1, #s.names do st.loc[s.names[j]] = "" end
                    flow_block(s.block, false)
                    local next_loc = {}
                    for k, _ in pairs(saved) do next_loc[k] = st.loc[k] end
                    st.loc = next_loc
                end
                return false
            end
            return false
        end

        flow_block(stmts, false)
        if is_chunk then global_specs = st.glob end
    end

    -- Pass 1: chunk-level statements (populates global_specs)
    local chunk_non_func = {}
    local chunk_funcs = {}
    for i = 1, #chunk.stmts do
        local st = chunk.stmts[i]
        if st.tag == "funcdef" or st.tag == "localfunc" then
            chunk_funcs[#chunk_funcs + 1] = st
        else
            chunk_non_func[#chunk_non_func + 1] = st
        end
    end
    flow_func(chunk_non_func, {}, true)
    -- Pass 2: file-level functions see finalized global_specs
    for i = 1, #chunk_funcs do
        flow_func(chunk_funcs[i].func.block, global_specs, false)
    end
end

function analyze(chunk, ir)
    analyze_table_shapes(chunk, ir)
    compute_var_spec_annotations(chunk, ir)
end
