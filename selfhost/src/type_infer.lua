-- 纯 Lua 类型推断与数学/表结构特化分析（对齐 TypeInferencer）。

package "type_infer"

local TI_INT, TI_FLOAT, TI_DYNAMIC = "INT", "FLOAT", "DYNAMIC"
local TI_MAX_MATH_PARAMS = 8
local TI_MAX_SPEC_ITERS = 16

function is_num(t) return t == TI_INT or t == TI_FLOAT end

local function ti_merge(a, b)
    if a == nil then return b or TI_DYNAMIC end
    if b == nil then return a end
    if a == TI_DYNAMIC or b == TI_DYNAMIC then return TI_DYNAMIC end
    if a == b then return a end
    if (a == TI_INT and b == TI_FLOAT) or (a == TI_FLOAT and b == TI_INT) then return TI_FLOAT end
    return TI_DYNAMIC
end

function math_kind(bitmask, bit_index)
    if ((bitmask >> bit_index) & 1) ~= 0 then return TI_FLOAT end
    return TI_INT
end

function math_ctype(t)
    if t == TI_FLOAT then return "double" end
    return "int64_t"
end

function ret_ctype(t)
    if t == TI_INT then return "int64_t" end
    if t == TI_FLOAT then return "double" end
    return "CVar"
end

function spec_func_name(base, math_indices, bitmask)
    local name = base
    for i = 1, #math_indices do
        name = name .. "_" .. (math_kind(bitmask, i - 1) == TI_FLOAT and "1" or "0")
    end
    return name
end

function box_native(expr, t)
    if t == TI_INT then return "(CVar){.type_ = VAR_INT, .data_.i = (int64_t)(" .. expr .. ")}" end
    return "(CVar){.type_ = VAR_FLOAT, .data_.f = (double)(" .. expr .. ")}"
end

function binop_result(op, lt, rt)
    if not is_num(lt) or not is_num(rt) then return TI_DYNAMIC end
    if op == "/" or op == "^" then return TI_FLOAT end
    if op == "+" or op == "-" or op == "*" or op == "//" or op == "%" then
        return (lt == TI_INT and rt == TI_INT) and TI_INT or TI_FLOAT
    end
    if op == "&" or op == "|" or op == "~" or op == "<<" or op == ">>" then return TI_INT end
    if op == "and" then return rt end
    if op == "or" then return lt end
    return TI_DYNAMIC
end

local function is_c_const_numeric_exp(e)
    if e == nil then return false end
    local t = e.tag
    if t == "number" then return true end
    if t == "paren" then return is_c_const_numeric_exp(e.e) end
    if t == "unop" then
        if e.op == "-" or e.op == "~" then return is_c_const_numeric_exp(e.e) end
        return false
    end
    if t == "binop" then
        local op = e.op
        if op == "+" or op == "-" or op == "*" or op == "/" or op == "&" or op == "|" or op == "~" then
            return is_c_const_numeric_exp(e.l) and is_c_const_numeric_exp(e.r)
        end
        return false
    end
    return false
end

local function is_expandable(node)
    return node ~= nil and (node.tag == "call" or node.tag == "vararg")
end

-- ── TypeEnvironment ──

local function new_env()
    local scopes = { {} }
    local env = {}
    env.enter = function()
        scopes[#scopes + 1] = {}
    end
    env.exit = function()
        if #scopes > 1 then scopes[#scopes] = nil end
    end
    env.define = function(name, t, binding, init_node, is_param)
        scopes[#scopes][name] = {
            type = t,
            binding = binding,
            init_node = init_node,
            is_param = is_param or false,
        }
    end
    env.has = function(name)
        for i = #scopes, 1, -1 do
            if scopes[i][name] ~= nil then return true end
        end
        return false
    end
    env.lookup = function(name)
        for i = #scopes, 1, -1 do
            local e = scopes[i][name]
            if e ~= nil then return e.type end
        end
        return TI_DYNAMIC
    end
    env.lookup_entry = function(name)
        for i = #scopes, 1, -1 do
            local e = scopes[i][name]
            if e ~= nil then return e end
        end
        return nil
    end
    env.update = function(name, new_t, snap, btypes, tctx)
        for i = #scopes, 1, -1 do
            local entry = scopes[i][name]
            if entry ~= nil then
                local old_t = entry.type
                local merged = ti_merge(old_t, new_t)
                entry.type = merged
                if merged ~= old_t then
                    if not tctx.skip_post then
                        if entry.init_node ~= nil then snap[entry.init_node] = (merged ~= TI_DYNAMIC) and merged or nil end
                        if entry.binding ~= nil then btypes[entry.binding] = merged end
                    end
                    if tctx.loop_depth > 0 and tctx.decl_overrides ~= nil and entry.binding ~= nil then
                        local b = entry.binding
                        local prev_ov = tctx.decl_overrides[b] or old_t
                        local next_ov = ti_merge(prev_ov, merged)
                        if tctx.decl_overrides[b] ~= next_ov then
                            tctx.decl_overrides[b] = next_ov
                            tctx.any_widened = true
                        end
                    end
                end
                return merged
            end
        end
        return TI_DYNAMIC
    end
    return env
end

-- ── Core AST inference engine ──

local function resolve_callee_func(fc, include_local)
    if fc.method ~= nil then return nil end
    local fn = fc.func
    if fn == nil or fn.tag ~= "ident" or fn.ref == nil then return nil end
    if fn.ref.kind == "filefunc" then return fn.ref.func end
    if fn.ref.kind == "filelocal" and fn.ref.binding ~= nil and fn.ref.binding.funcnode ~= nil then
        return fn.ref.binding.funcnode
    end
    if include_local and fn.ref.kind == "local" and fn.ref.binding ~= nil and fn.ref.binding.funcnode ~= nil then
        return fn.ref.binding.funcnode
    end
    return nil
end

local function infer_engine(stmts, tctx)
    local env = tctx.env
    local snap = tctx.snap
    local btypes = tctx.btypes

    local infer_exp, infer_stmt, infer_block

    local function rec(node, t)
        if t ~= TI_DYNAMIC then
            snap[node] = t
        else
            snap[node] = nil
        end
        return t
    end

    infer_exp = function(e)
        if e == nil then return TI_DYNAMIC end
        local tag = e.tag
        if tag == "number" then
            local info = table_spec.classify_const_number(e)
            local t = (info ~= nil and table_spec.const_number_is_int_value(info, e)) and TI_INT or TI_FLOAT
            return rec(e, t)
        elseif tag == "paren" then
            return rec(e, infer_exp(e.e))
        elseif tag == "ident" then
            local ref = e.ref
            if ref ~= nil and ref.kind == "local" and ref.binding ~= nil and ref.binding.boxed then
                return rec(e, TI_DYNAMIC)
            end
            if env.has(e.name) then
                return rec(e, env.lookup(e.name))
            end
            if ref ~= nil and ref.kind == "filelocal" and ref.binding ~= nil then
                local ft = tctx.file_level_types[ref.binding]
                if ft ~= nil then return rec(e, ft) end
            end
            return rec(e, TI_DYNAMIC)
        elseif tag == "binop" then
            local lt = infer_exp(e.l)
            local rt = infer_exp(e.r)
            local op = e.op
            if op == "or" then
                if e.l.tag == "binop" and e.l.op == "and" then
                    local v1t = snap[e.l.r] or TI_DYNAMIC
                    if is_num(v1t) and is_num(rt) then
                        return rec(e, (v1t == rt) and v1t or TI_FLOAT)
                    end
                    return rec(e, TI_DYNAMIC)
                end
                if is_num(lt) and is_num(rt) then return rec(e, lt) end
                return rec(e, TI_DYNAMIC)
            end
            return rec(e, binop_result(op, lt, rt))
        elseif tag == "unop" then
            local rt = infer_exp(e.e)
            if e.op == "-" then
                local info = table_spec.classify_const_number(e)
                if info ~= nil then
                    return rec(e, table_spec.const_number_is_int_value(info, e) and TI_INT or TI_FLOAT)
                end
                if is_num(rt) then return rec(e, rt) end
                return rec(e, TI_DYNAMIC)
            elseif e.op == "~" then
                return rec(e, is_num(rt) and TI_INT or TI_DYNAMIC)
            elseif e.op == "#" then
                return rec(e, TI_INT)
            end
            return rec(e, TI_DYNAMIC)
        elseif tag == "call" then
            infer_exp(e.func)
            for i = 1, #e.args do infer_exp(e.args[i]) end
            if tctx.math_positions ~= nil and tctx.assumed_ret ~= nil then
                local callee = resolve_callee_func(e, false)
                if callee ~= nil and not env.has(e.func.name) then
                    local mpos = tctx.math_positions[callee.cname]
                    local rts = tctx.assumed_ret[callee.cname]
                    if mpos ~= nil and rts ~= nil then
                        local bitmask = 0
                        local ok = true
                        for i = 1, #mpos do
                            local pos = mpos[i] + 1
                            if pos > #e.args then ok = false; break end
                            local at = snap[e.args[pos]] or TI_DYNAMIC
                            if at == TI_FLOAT then
                                bitmask = bitmask | (1 << (i - 1))
                            elseif at ~= TI_INT then
                                ok = false; break
                            end
                        end
                        if ok and rts[bitmask] ~= nil then
                            return rec(e, rts[bitmask])
                        end
                    end
                end
            end
            return rec(e, TI_DYNAMIC)
        elseif tag == "field" then
            infer_exp(e.obj)
            return rec(e, TI_DYNAMIC)
        elseif tag == "index" then
            infer_exp(e.obj); infer_exp(e.key)
            return rec(e, TI_DYNAMIC)
        elseif tag == "table" then
            for i = 1, #e.fields do
                infer_exp(e.fields[i].key)
                infer_exp(e.fields[i].value)
            end
            return rec(e, TI_DYNAMIC)
        elseif tag == "func" then
            if not tctx.is_trial then
                infer_func_main(e, tctx)
            end
            return rec(e, TI_DYNAMIC)
        end
        return rec(e, TI_DYNAMIC)
    end

    infer_block = function(bl, new_scope)
        if bl == nil then return end
        if new_scope then env.enter() end
        for i = 1, #bl do infer_stmt(bl[i]) end
        if not tctx.skip_post then
            for i = 1, #bl do
                local st = bl[i]
                if st.tag == "local" then
                    for j = 1, #st.names do
                        local b = st.bindings[j]
                        local final_t = b.boxed and TI_DYNAMIC or env.lookup(st.names[j])
                        btypes[b] = final_t
                        if j <= #st.exps then rec(st.exps[j], final_t) end
                    end
                end
            end
        end
        if new_scope then env.exit() end
    end

    infer_stmt = function(st)
        local tag = st.tag
        if tag == "local" then
            local last_exp = st.exps[#st.exps]
            local last_expand = is_expandable(last_exp)
            for i = 1, #st.names do
                local b = st.bindings[i]
                local t = TI_DYNAMIC
                local init_node = nil
                if i <= #st.exps then
                    init_node = st.exps[i]
                    local et = infer_exp(init_node)
                    if not (i == #st.exps and #st.names > #st.exps and last_expand) then
                        t = et
                    end
                end
                if b.boxed then t = TI_DYNAMIC end
                if tctx.decl_overrides ~= nil and tctx.decl_overrides[b] ~= nil then
                    t = ti_merge(t, tctx.decl_overrides[b])
                end
                env.define(st.names[i], t, b, init_node, false)
                btypes[b] = t
                if tctx.is_chunk_top and not tctx.is_trial then
                    if is_num(t) and init_node ~= nil and is_c_const_numeric_exp(init_node) then
                        tctx.file_level_types[b] = t
                    else
                        tctx.file_level_types[b] = TI_DYNAMIC
                    end
                end
            end
            for i = #st.names + 1, #st.exps do infer_exp(st.exps[i]) end
        elseif tag == "assign" then
            local rhs_types = {}
            for i = 1, #st.exps do rhs_types[i] = infer_exp(st.exps[i]) end
            local last_exp = st.exps[#st.exps]
            local last_expand = is_expandable(last_exp)
            for i = 1, #st.targets do
                local tg = st.targets[i]
                local rt = TI_DYNAMIC
                if i <= #st.exps and not (i == #st.exps and #st.targets > #st.exps and last_expand) then
                    rt = rhs_types[i]
                end
                if tg.tag == "ident" then
                    local ref = tg.ref
                    if ref ~= nil and ref.kind == "local" and ref.binding ~= nil and ref.binding.boxed then
                        env.update(tg.name, TI_DYNAMIC, snap, btypes, tctx)
                    elseif tctx.pinned_vars ~= nil and tctx.pinned_vars[tg.name] then
                        -- pinned math param keeps its assumed native type
                    else
                        env.update(tg.name, rt, snap, btypes, tctx)
                    end
                elseif tg.tag == "field" then
                    infer_exp(tg.obj)
                elseif tg.tag == "index" then
                    infer_exp(tg.obj); infer_exp(tg.key)
                end
            end
        elseif tag == "fornum" then
            local bt = infer_exp(st.init)
            local et = infer_exp(st.limit)
            local spt = (st.step ~= nil) and infer_exp(st.step) or TI_INT
            local all_num = is_num(bt) and is_num(et) and (st.step == nil or is_num(spt))
            local lua_int = (bt == TI_INT) and (st.step == nil or spt == TI_INT) and is_num(et)
            local b = st.binding
            local lt = b.boxed and TI_DYNAMIC or (lua_int and TI_INT or (all_num and TI_FLOAT or TI_DYNAMIC))
            if tctx.decl_overrides ~= nil and tctx.decl_overrides[b] ~= nil then
                lt = ti_merge(lt, tctx.decl_overrides[b])
            end
            env.enter()
            env.define(st.var, lt, b, st, false)
            btypes[b] = lt
            tctx.loop_depth = tctx.loop_depth + 1
            infer_block(st.block, false)
            tctx.loop_depth = tctx.loop_depth - 1
            local final_t = b.boxed and TI_DYNAMIC or env.lookup(st.var)
            rec(st, final_t)
            btypes[b] = final_t
            env.exit()
        elseif tag == "forin" then
            for i = 1, #st.exps do infer_exp(st.exps[i]) end
            env.enter()
            for i = 1, #st.names do
                local b = st.bindings[i]
                env.define(st.names[i], TI_DYNAMIC, b, nil, false)
                btypes[b] = TI_DYNAMIC
            end
            tctx.loop_depth = tctx.loop_depth + 1
            infer_block(st.block, false)
            tctx.loop_depth = tctx.loop_depth - 1
            env.exit()
        elseif tag == "while" then
            infer_exp(st.cond)
            tctx.loop_depth = tctx.loop_depth + 1
            infer_block(st.block, true)
            tctx.loop_depth = tctx.loop_depth - 1
        elseif tag == "repeat" then
            env.enter()
            tctx.loop_depth = tctx.loop_depth + 1
            infer_block(st.block, false)
            infer_exp(st.cond)
            tctx.loop_depth = tctx.loop_depth - 1
            env.exit()
        elseif tag == "if" then
            for i = 1, #st.clauses do
                infer_exp(st.clauses[i].cond)
                infer_block(st.clauses[i].block, true)
            end
            if st.else_block ~= nil then infer_block(st.else_block, true) end
        elseif tag == "do" then
            infer_block(st.block, true)
        elseif tag == "return" then
            for i = 1, #st.exps do infer_exp(st.exps[i]) end
        elseif tag == "callstmt" then
            infer_exp(st.call)
        elseif tag == "localfunc" then
            env.define(st.name, TI_DYNAMIC, st.binding, nil, false)
            btypes[st.binding] = TI_DYNAMIC
            if not tctx.is_trial then infer_func_main(st.func, tctx) end
        elseif tag == "funcdef" then
            if not tctx.is_trial then infer_func_main(st.func, tctx) end
        end
    end

    infer_block(stmts, false)
end

-- Run main-pass inference on a function body with loop-carried widening fixpoint
function infer_func_main(f, outer_tctx)
    local overrides = {}
    local final_snap, final_btypes
    for _ = 1, TI_MAX_SPEC_ITERS do
        local fsnap = {}
        local fbtypes = {}
        local env = new_env()
        for i = 1, #f.info.params do
            local pb = f.info.params[i]
            env.define(pb.name, TI_DYNAMIC, pb, nil, true)
            fbtypes[pb] = TI_DYNAMIC
        end
        local ftctx = {
            env = env,
            snap = fsnap,
            btypes = fbtypes,
            func_snaps = outer_tctx.func_snaps,
            file_level_types = outer_tctx.file_level_types,
            decl_overrides = overrides,
            any_widened = false,
            loop_depth = 0,
            skip_post = false,
            is_trial = false,
            is_chunk_top = false,
        }
        infer_engine(f.block, ftctx)
        final_snap = fsnap
        final_btypes = fbtypes
        if not ftctx.any_widened then break end
    end
    if outer_tctx.func_snaps ~= nil then
        outer_tctx.func_snaps[f] = final_snap
    end
    for k, v in pairs(final_btypes) do outer_tctx.btypes[k] = v end
end

-- ── Math parameter specialization helpers ──

local function run_trial(f, assumed, file_level_types, math_positions, assumed_ret, skip_post)
    local pinned = {}
    for i = 1, #f.info.params do
        local pb = f.info.params[i]
        local at = assumed[pb.name]
        if is_num(at) and not pb.boxed then pinned[pb.name] = true end
    end
    local overrides = {}
    local prev_snap = nil
    local final_btypes = {}
    for _ = 1, TI_MAX_SPEC_ITERS do
        local snap = {}
        local btypes = {}
        local env = new_env()
        for i = 1, #f.info.params do
            local pb = f.info.params[i]
            local at = (not pb.boxed and assumed[pb.name]) or TI_DYNAMIC
            env.define(pb.name, at, pb, nil, not pb.boxed)
            btypes[pb] = at
        end
        local tctx = {
            env = env,
            snap = snap,
            btypes = btypes,
            file_level_types = file_level_types,
            decl_overrides = overrides,
            any_widened = false,
            loop_depth = 0,
            skip_post = skip_post,
            is_trial = true,
            is_chunk_top = false,
            pinned_vars = pinned,
            math_positions = math_positions,
            assumed_ret = assumed_ret,
        }
        infer_engine(f.block, tctx)
        final_btypes = btypes
        local same = (prev_snap ~= nil) and (not tctx.any_widened)
        if same then
            for k, v in pairs(snap) do
                if prev_snap[k] ~= v then same = false; break end
            end
        end
        if same then
            for k, v in pairs(prev_snap) do
                if snap[k] ~= v then same = false; break end
            end
        end
        prev_snap = snap
        if same then break end
    end
    return prev_snap or {}, final_btypes
end

-- Effective return count analysis for IsEligibleForMathSpec
local function compute_effective_returns(file_funcs)
    local eff = {}
    for i = 1, #file_funcs do eff[file_funcs[i]] = 1 end

    local function check_stmts(stmts, cur_f)
        local res = nil
        local function merge_r(r)
            if r == -1 then res = -1; return end
            if res == nil then res = r
            elseif res ~= r then res = -1 end
        end
        for i = 1, #stmts do
            local st = stmts[i]
            local tag = st.tag
            if tag == "return" then
                if #st.exps == 0 then
                    merge_r(0)
                else
                    local last = st.exps[#st.exps]
                    if last.tag == "vararg" then
                        merge_r(-1)
                    elseif last.tag == "call" then
                        local callee = resolve_callee_func(last, true)
                        if callee ~= nil and eff[callee] ~= nil and eff[callee] >= 0 then
                            merge_r((#st.exps - 1) + eff[callee])
                        else
                            merge_r(-1)
                        end
                    else
                        merge_r(#st.exps)
                    end
                end
            elseif tag == "if" then
                for j = 1, #st.clauses do merge_r(check_stmts(st.clauses[j].block, cur_f)) end
                if st.else_block ~= nil then merge_r(check_stmts(st.else_block, cur_f)) end
            elseif tag == "while" or tag == "repeat" or tag == "fornum" or tag == "forin" or tag == "do" then
                merge_r(check_stmts(st.block, cur_f))
            end
            if res == -1 then return -1 end
        end
        return res
    end

    for _ = 1, 16 do
        local changed = false
        for i = 1, #file_funcs do
            local f = file_funcs[i]
            local r = check_stmts(f.block, f)
            if r == nil then r = 0 end
            if eff[f] ~= r then eff[f] = r; changed = true end
        end
        if not changed then break end
    end
    return eff
end

local function is_eligible_math(f, eff)
    local function check(stmts)
        for i = 1, #stmts do
            local st = stmts[i]
            local tag = st.tag
            if tag == "return" then
                if #st.exps > 1 then return false end
                if #st.exps == 1 then
                    local only = st.exps[1]
                    if only.tag == "vararg" then return false end
                    if only.tag == "call" then
                        local callee = resolve_callee_func(only, true)
                        if callee == nil or eff[callee] ~= 1 then return false end
                    end
                end
            elseif tag == "if" then
                for j = 1, #st.clauses do
                    if not check(st.clauses[j].block) then return false end
                end
                if st.else_block ~= nil and not check(st.else_block) then return false end
            elseif tag == "while" or tag == "repeat" or tag == "fornum" or tag == "forin" or tag == "do" then
                if not check(st.block) then return false end
            end
        end
        return true
    end
    return check(f.block)
end

local function is_statically_non_numeric(e)
    if e == nil then return false end
    local t = e.tag
    if t == "nil" or t == "true" or t == "false" or t == "string" or t == "table" or t == "func" then
        return true
    elseif t == "paren" then
        return is_statically_non_numeric(e.e)
    elseif t == "unop" then
        return e.op == "not"
    elseif t == "binop" then
        local op = e.op
        if op == ".." or op == "<" or op == "<=" or op == ">" or op == ">=" or op == "==" or op == "~=" then
            return true
        elseif op == "and" then
            return is_statically_non_numeric(e.r)
        elseif op == "or" then
            return is_statically_non_numeric(e.l) and is_statically_non_numeric(e.r)
        end
    end
    return false
end

local function is_param_compatible(f, param_binding)
    local non_num_bindings = {}
    local reassigned_bindings = {}
    local function scan_stmts(bl)
        for i = 1, #bl do
            local st = bl[i]
            local tag = st.tag
            if tag == "local" then
                for j = 1, #st.names do
                    if j <= #st.exps and is_statically_non_numeric(st.exps[j]) then
                        non_num_bindings[st.bindings[j]] = true
                    end
                end
            elseif tag == "assign" then
                for j = 1, #st.targets do
                    local tg = st.targets[j]
                    if tg.tag == "ident" and tg.ref ~= nil and tg.ref.kind == "local" then
                        if j <= #st.exps and not is_statically_non_numeric(st.exps[j]) then
                            reassigned_bindings[tg.ref.binding] = true
                        end
                    end
                end
            elseif tag == "if" then
                for j = 1, #st.clauses do scan_stmts(st.clauses[j].block) end
                if st.else_block ~= nil then scan_stmts(st.else_block) end
            elseif tag == "while" or tag == "repeat" or tag == "fornum" or tag == "forin" or tag == "do" then
                scan_stmts(st.block)
            end
        end
    end
    scan_stmts(f.block)

    local function check_stmts(bl)
        for i = 1, #bl do
            local st = bl[i]
            local tag = st.tag
            if tag == "assign" then
                for j = 1, #st.targets do
                    local tg = st.targets[j]
                    if tg.tag == "ident" and tg.ref ~= nil and tg.ref.binding == param_binding then
                        local rhs = st.exps[j]
                        if rhs ~= nil then
                            if is_statically_non_numeric(rhs) then return false end
                            if rhs.tag == "ident" and rhs.ref ~= nil and rhs.ref.kind == "local" then
                                local rb = rhs.ref.binding
                                if non_num_bindings[rb] and not reassigned_bindings[rb] then
                                    return false
                                end
                            end
                        end
                    end
                end
            elseif tag == "if" then
                for j = 1, #st.clauses do
                    if not check_stmts(st.clauses[j].block) then return false end
                end
                if st.else_block ~= nil and not check_stmts(st.else_block) then return false end
            elseif tag == "while" or tag == "repeat" or tag == "fornum" or tag == "forin" or tag == "do" then
                if not check_stmts(st.block) then return false end
            end
        end
        return true
    end
    return check_stmts(f.block)
end

local function check_arith_changes(typed_map, compare_map, f, improvement_mode, math_positions)
    local found = false
    local function check_node(n)
        if found then return end
        local tag = n.tag
        if tag == "binop" then
            local op = n.op
            if op == "+" or op == "-" or op == "*" or op == "/" or op == "//" or op == "^" or op == "%" or op == "&" or op == "|" or op == "~" or op == "<<" or op == ">>" then
                local tt = typed_map[n] or TI_DYNAMIC
                local ct = compare_map[n] or TI_DYNAMIC
                if is_num(tt) and (improvement_mode and ct == TI_DYNAMIC or (not improvement_mode and ct ~= tt)) then
                    found = true
                end
            elseif op == "<" or op == "<=" or op == ">" or op == ">=" then
                local ltt, rtt = typed_map[n.l] or TI_DYNAMIC, typed_map[n.r] or TI_DYNAMIC
                local lct, rct = compare_map[n.l] or TI_DYNAMIC, compare_map[n.r] or TI_DYNAMIC
                if is_num(ltt) and is_num(rtt) then
                    if improvement_mode then
                        if lct == TI_DYNAMIC or rct == TI_DYNAMIC then found = true end
                    else
                        if lct ~= ltt or rct ~= rtt then found = true end
                    end
                end
            end
        elseif tag == "unop" and (n.op == "-" or n.op == "~") then
            local tt = typed_map[n] or TI_DYNAMIC
            local ct = compare_map[n] or TI_DYNAMIC
            if is_num(tt) and (improvement_mode and ct == TI_DYNAMIC or (not improvement_mode and ct ~= tt)) then
                found = true
            end
        elseif tag == "fornum" then
            local tt = typed_map[n] or TI_DYNAMIC
            local ct = compare_map[n] or TI_DYNAMIC
            if is_num(tt) and (improvement_mode and ct == TI_DYNAMIC or (not improvement_mode and ct ~= tt)) then
                found = true
            end
        elseif tag == "call" and math_positions ~= nil then
            local callee = resolve_callee_func(n, false)
            if callee ~= nil and math_positions[callee.cname] ~= nil then
                local mpos = math_positions[callee.cname]
                for i = 1, #mpos do
                    local pos = mpos[i] + 1
                    if pos > #n.args then return end
                    local arg = n.args[pos]
                    local tt = typed_map[arg] or TI_DYNAMIC
                    local ct = compare_map[arg] or TI_DYNAMIC
                    if is_num(tt) and ct ~= tt then found = true; return end
                end
            end
        end
    end

    local walk_exp, walk_stmts
    walk_exp = function(e)
        if e == nil or found then return end
        check_node(e)
        local t = e.tag
        if t == "binop" then walk_exp(e.l); walk_exp(e.r)
        elseif t == "unop" or t == "paren" then walk_exp(e.e)
        elseif t == "field" then walk_exp(e.obj)
        elseif t == "index" then walk_exp(e.obj); walk_exp(e.key)
        elseif t == "call" then
            walk_exp(e.func)
            for i = 1, #e.args do walk_exp(e.args[i]) end
        elseif t == "table" then
            for i = 1, #e.fields do walk_exp(e.fields[i].key); walk_exp(e.fields[i].value) end
        end
    end
    walk_stmts = function(bl)
        if bl == nil or found then return end
        for i = 1, #bl do
            if found then return end
            local st = bl[i]
            local tag = st.tag
            if tag == "local" then
                for j = 1, #st.exps do walk_exp(st.exps[j]) end
            elseif tag == "assign" then
                for j = 1, #st.exps do walk_exp(st.exps[j]) end
                for j = 1, #st.targets do
                    local tg = st.targets[j]
                    if tg.tag == "field" then walk_exp(tg.obj)
                    elseif tg.tag == "index" then walk_exp(tg.obj); walk_exp(tg.key) end
                end
            elseif tag == "callstmt" then walk_exp(st.call)
            elseif tag == "return" then
                for j = 1, #st.exps do walk_exp(st.exps[j]) end
            elseif tag == "if" then
                for j = 1, #st.clauses do walk_exp(st.clauses[j].cond); walk_stmts(st.clauses[j].block) end
                walk_stmts(st.else_block)
            elseif tag == "while" or tag == "repeat" then
                walk_exp(st.cond); walk_stmts(st.block)
            elseif tag == "do" then walk_stmts(st.block)
            elseif tag == "fornum" then
                check_node(st)
                walk_exp(st.init); walk_exp(st.limit); walk_exp(st.step); walk_stmts(st.block)
            elseif tag == "forin" then
                for j = 1, #st.exps do walk_exp(st.exps[j]) end
                walk_stmts(st.block)
            end
        end
    end
    walk_stmts(f.block)
    return found
end

local function collect_return_info(f)
    local ret_exps = {}
    local function all_paths_return(bl)
        if bl == nil or #bl == 0 then return false end
        for i = 1, #bl do
            local st = bl[i]
            if st.tag == "return" then return true
            elseif st.tag == "do" then
                if all_paths_return(st.block) then return true end
            elseif st.tag == "if" then
                if st.else_block ~= nil then
                    local ok = true
                    for j = 1, #st.clauses do
                        if not all_paths_return(st.clauses[j].block) then ok = false; break end
                    end
                    if ok and all_paths_return(st.else_block) then return true end
                end
            end
        end
        return false
    end
    local function collect(bl)
        if bl == nil then return end
        for i = 1, #bl do
            local st = bl[i]
            local tag = st.tag
            if tag == "return" then
                if #st.exps == 0 then ret_exps[#ret_exps + 1] = false
                else ret_exps[#ret_exps + 1] = st.exps[1] end
            elseif tag == "if" then
                for j = 1, #st.clauses do collect(st.clauses[j].block) end
                collect(st.else_block)
            elseif tag == "while" or tag == "repeat" or tag == "fornum" or tag == "forin" or tag == "do" then
                collect(st.block)
            end
        end
    end
    collect(f.block)
    return { ends_with_return = all_paths_return(f.block), ret_exps = ret_exps }
end

local function compute_ret_from_snap(snap, ret_info)
    if not ret_info.ends_with_return or #ret_info.ret_exps == 0 then return TI_DYNAMIC end
    local actual = TI_INT
    for i = 1, #ret_info.ret_exps do
        local re = ret_info.ret_exps[i]
        if re == false then return TI_DYNAMIC end
        local t = snap[re] or TI_DYNAMIC
        if t == TI_FLOAT then
            if actual == TI_INT then actual = TI_FLOAT end
        elseif t ~= TI_INT then
            return TI_DYNAMIC
        end
    end
    return actual
end

local function snap_equal(a, b)
    if a == nil or b == nil then return false end
    for k, v in pairs(a) do if b[k] ~= v then return false end end
    for k, v in pairs(b) do if a[k] ~= v then return false end end
    return true
end

-- ── Main entry point ──

function infer_specializations(chunk, resolved)
    local ir = {
        main_eval_types = {},
        func_snaps = {},
        main_binding_types = {},
        global_const_vars = {},
        math_by_cname = {},
        table_spec_infos = {},
        spec_type_metadata = {},
        var_spec_annotations = {},
    }

    -- Step 1: Main pass type inference
    local file_level_types = {}
    local chunk_tctx = {
        env = new_env(),
        snap = ir.main_eval_types,
        func_snaps = ir.func_snaps,
        btypes = ir.main_binding_types,
        file_level_types = file_level_types,
        decl_overrides = {},
        any_widened = false,
        loop_depth = 0,
        skip_post = false,
        is_trial = false,
        is_chunk_top = true,
    }
    infer_engine(chunk.stmts, chunk_tctx)
    ir.global_const_vars = file_level_types

    -- Step 2: Collect file-level candidate functions for math specialization
    local file_funcs = {}
    for i = 1, #chunk.stmts do
        local st = chunk.stmts[i]
        if (st.tag == "funcdef" or st.tag == "localfunc") and st.func ~= nil then
            file_funcs[#file_funcs + 1] = st.func
        elseif st.tag == "local" then
            for j = 1, #st.names do
                if j <= #st.exps and st.exps[j].tag == "func" then
                    file_funcs[#file_funcs + 1] = st.exps[j]
                end
            end
        end
    end
    local eff = compute_effective_returns(resolved.all_funcs)

    -- Step 3: Multi-pass math parameter discovery
    local math_positions = {}
    local discovered = {}
    for _ = 1, TI_MAX_SPEC_ITERS do
        local new_disc = false
        for i = 1, #file_funcs do
            local f = file_funcs[i]
            if math_positions[f.cname] == nil and #f.params > 0 and not f.vararg and is_eligible_math(f, eff) then
                local base_ass, all_int_ass = {}, {}
                for j = 1, #f.info.params do
                    local pn = f.info.params[j].name
                    base_ass[pn] = TI_DYNAMIC
                    all_int_ass[pn] = TI_INT
                end
                local base_snap = run_trial(f, base_ass, file_level_types, nil, nil, true)
                local all_int_snap = run_trial(f, all_int_ass, file_level_types, nil, nil, true)
                if check_arith_changes(all_int_snap, base_snap, f, true, math_positions) then
                    local indices = {}
                    for j = 1, #f.info.params do
                        local pb = f.info.params[j]
                        if is_param_compatible(f, pb) then
                            local without_ass = {}
                            for k = 1, #f.info.params do
                                local pn = f.info.params[k].name
                                without_ass[pn] = (k == j) and TI_DYNAMIC or TI_INT
                            end
                            local without_snap = run_trial(f, without_ass, file_level_types, nil, nil, true)
                            if check_arith_changes(all_int_snap, without_snap, f, false, math_positions) then
                                indices[#indices + 1] = j - 1
                            end
                        end
                    end
                    if #indices > 0 and #indices <= TI_MAX_MATH_PARAMS then
                        math_positions[f.cname] = indices
                        discovered[#discovered + 1] = f
                        new_disc = true
                    end
                end
            end
        end
        if not new_disc then break end
    end

    -- Step 4: Fixpoint specialization return types & snapshots
    if #discovered > 0 then
        local assumed_ret = {}
        local ret_infos = {}
        local snaps_by_cname = {}
        local btypes_by_cname = {}
        for i = 1, #discovered do
            local f = discovered[i]
            local mpos = math_positions[f.cname]
            local nspecs = 1 << #mpos
            assumed_ret[f.cname] = {}
            snaps_by_cname[f.cname] = {}
            btypes_by_cname[f.cname] = {}
            ret_infos[f.cname] = collect_return_info(f)
            for bm = 0, nspecs - 1 do assumed_ret[f.cname][bm] = TI_INT end
        end

        for _ = 1, TI_MAX_SPEC_ITERS do
            local changed = false
            for i = 1, #discovered do
                local f = discovered[i]
                local mpos = math_positions[f.cname]
                local nspecs = 1 << #mpos
                local rinfo = ret_infos[f.cname]
                for bm = 0, nspecs - 1 do
                    local assumed = {}
                    for j = 1, #f.info.params do
                        local bit = nil
                        for k = 1, #mpos do
                            if mpos[k] == j - 1 then bit = k - 1; break end
                        end
                        assumed[f.info.params[j].name] = (bit ~= nil) and math_kind(bm, bit) or TI_DYNAMIC
                    end
                    local new_snap, new_btypes = run_trial(f, assumed, file_level_types, math_positions, assumed_ret, false)
                    local new_ret = compute_ret_from_snap(new_snap, rinfo)
                    if new_ret ~= assumed_ret[f.cname][bm] or not snap_equal(new_snap, snaps_by_cname[f.cname][bm]) then
                        assumed_ret[f.cname][bm] = new_ret
                        snaps_by_cname[f.cname][bm] = new_snap
                        btypes_by_cname[f.cname][bm] = new_btypes
                        changed = true
                    end
                end
            end
            if not changed then break end
        end

        for i = 1, #discovered do
            local f = discovered[i]
            local pnames = {}
            for j = 1, #f.info.params do pnames[j] = f.info.params[j].name end
            ir.math_by_cname[f.cname] = {
                indices = math_positions[f.cname],
                param_names = pnames,
                ret_types = assumed_ret[f.cname],
                snapshots = snaps_by_cname[f.cname],
                binding_types = btypes_by_cname[f.cname],
                funcnode = f,
            }
        end
    end

    -- Step 5: Table shape & flow-sensitive annotations
    table_spec.analyze(chunk, ir)

    return ir
end
