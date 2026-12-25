-- 纯 Lua 语义分析器（作用域、upvalue、const、goto/label、kernel 模式与常量折叠）。

package "semantic"

-- ── 语义分析 ──
-- 一趟遍历完成：作用域与绑定分配、upvalue 捕获收集、文件级规则、已知函数 arity 检查。
-- 结果写回 AST：ident 节点的 ref、func 节点的 info（C 名/参数绑定/upvalue 列表）。

-- 与种子 State 默认注册表对齐（src/native 各 RegisterNativeFunction 名称全量核对）：
-- 模块根按 "root." 前缀识别（vm.h HasNativeFunctionWithPrefix 语义），裸名函数全量列出。
local known_native_roots = {
    ["string"] = true, ["table"] = true, ["math"] = true, ["os"] = true,
    ["io"] = true, ["utf8"] = true, ["json"] = true, ["csv"] = true,
    ["xml"] = true, ["yaml"] = true, ["toml"] = true, ["ini"] = true,
    ["log"] = true, ["random"] = true, ["mysql"] = true, ["mysql_pool"] = true,
    ["redis"] = true, ["http"] = true, ["net"] = true, ["timer"] = true, ["event"] = true,
    ["runtime"] = true, ["protobuf"] = true, ["serialize"] = true,
    ["sqlite"] = true, ["compress"] = true, ["crypto"] = true,
    ["container"] = true, ["process"] = true, ["url"] = true, ["flua"] = true, ["flua_rt"] = true,
}

local known_native_funcs = {
    ["print"] = true, ["pairs"] = true, ["ipairs"] = true, ["next"] = true,
    ["select"] = true, ["tostring"] = true, ["tonumber"] = true,
    ["type"] = true, ["pcall"] = true, ["xpcall"] = true, ["error"] = true,
    ["assert"] = true, ["load"] = true, ["loadfile"] = true, ["loadstring"] = true,
    ["dofile"] = true, ["collectgarbage"] = true,
    ["new_native_group"] = true, ["new_native_obj"] = true, ["get_native_obj"] = true,
    ["del_native_group"] = true, ["new_global_obj"] = true, ["get_global_obj"] = true,
    ["del_global_obj"] = true,
}

-- 编译选项经参数贯通（compile_main 第 4 参 / init 环境构造，禁止用文件级 const 表承载）：
-- mode="kernel" 时与种子 CheckKernelProfile 一致拒绝浮点字面量与 '/'；
-- version 供 _VERSION 常量折叠；symbols 为宿主已注册符号清单
-- （name -> "func"|"value"|"root"），与种子从 State 注册表取知识同源。

local function is_float_literal(text)
    local first = string.sub(text, 1, 1)
    if first == "0" and (string.sub(text, 2, 2) == "x" or string.sub(text, 2, 2) == "X") then
        for i = 3, #text do
            local c = string.sub(text, i, i)
            if c == "." or c == "p" or c == "P" then
                return true
            end
        end
        return false
    end
    for i = 1, #text do
        local c = string.sub(text, i, i)
        if c == "." or c == "e" or c == "E" then
            return true
        end
    end
    return false
end


local c_reserved_idents = {
    ["auto"] = true, ["break"] = true, ["case"] = true, ["char"] = true, ["const"] = true,
    ["continue"] = true, ["default"] = true, ["do"] = true, ["double"] = true, ["else"] = true,
    ["enum"] = true, ["extern"] = true, ["float"] = true, ["for"] = true, ["goto"] = true,
    ["if"] = true, ["inline"] = true, ["int"] = true, ["long"] = true, ["register"] = true,
    ["restrict"] = true, ["return"] = true, ["short"] = true, ["signed"] = true, ["sizeof"] = true,
    ["static"] = true, ["struct"] = true, ["switch"] = true, ["typedef"] = true, ["union"] = true,
    ["unsigned"] = true, ["void"] = true, ["volatile"] = true, ["while"] = true,
    ["_Alignas"] = true, ["_Alignof"] = true, ["_Atomic"] = true, ["_Bool"] = true,
    ["_Complex"] = true, ["_Generic"] = true, ["_Imaginary"] = true, ["_Noreturn"] = true,
    ["_Static_assert"] = true, ["_Thread_local"] = true, ["bool"] = true, ["class"] = true,
    ["template"] = true, ["typename"] = true, ["namespace"] = true, ["new"] = true,
    ["delete"] = true, ["this"] = true, ["operator"] = true, ["private"] = true,
    ["public"] = true, ["protected"] = true, ["virtual"] = true, ["override"] = true,
    ["final"] = true, ["constexpr"] = true, ["nullptr"] = true, ["true"] = true, ["false"] = true,
    ["catch"] = true, ["try"] = true, ["throw"] = true, ["using"] = true, ["friend"] = true,
    ["explicit"] = true, ["export"] = true, ["mutable"] = true, ["wchar_t"] = true,
    ["char16_t"] = true, ["char32_t"] = true, ["char8_t"] = true, ["noexcept"] = true,
    ["static_assert"] = true, ["thread_local"] = true, ["alignas"] = true, ["alignof"] = true,
    ["decltype"] = true, ["consteval"] = true, ["constinit"] = true, ["concept"] = true,
    ["requires"] = true, ["co_await"] = true, ["co_return"] = true, ["co_yield"] = true,
    ["and"] = true, ["or"] = true, ["not"] = true, ["xor"] = true, ["bitand"] = true,
    ["bitor"] = true, ["compl"] = true, ["and_eq"] = true, ["or_eq"] = true, ["xor_eq"] = true,
    ["not_eq"] = true, ["CVar"] = true, ["VarType"] = true, ["VarTable"] = true,
    ["VarClosure"] = true, ["State"] = true, ["stdin"] = true, ["stdout"] = true, ["stderr"] = true,
    ["_S"] = true, ["_CL"] = true, ["kNil"] = true, ["kTrue"] = true, ["kFalse"] = true,
}

local function sanitize_c_ident(name)
    if c_reserved_idents[name] then
        return "flua_id_" .. name
    end
    if string.sub(name, 1, 16) == "__fakelua_cache_" or string.sub(name, 1, 5) == "__fl_" or string.sub(name, 1, 7) == "fl_lua_" then
        return "flua_id_" .. name
    end
    local out = {}
    for i = 1, #name do
        local b = string.byte(name, i)
        if (b >= 65 and b <= 90) or (b >= 97 and b <= 122) or (b >= 48 and b <= 57) or b == 95 then
            out[#out + 1] = string.sub(name, i, i)
        else
            out[#out + 1] = "_"
        end
    end
    local s = table.concat(out)
    if s == "" then return "flua_id" end
    return s
end

function resolve(chunk, opts)
    local next_binding_id = 0
    local next_func_seq = 0
    local used_cnames = {
        ["__fakelua_bind"] = true, ["_S"] = true, ["__fakelua_init_flag__"] = true,
        ["fl_const_alloc"] = true, ["fl_const_alloc_false"] = true, ["fl_temp_heap"] = true,
        ["fl_const_heap"] = true, ["fl_lua_loc"] = true, ["fl_active_loc"] = true,
        ["fl_vm_version"] = true, ["fl_lua_file"] = true, ["fl_lua_frames"] = true,
        ["fl_lua_depth"] = true, ["fl_active_base"] = true, ["fl_lua_fn_map"] = true,
        ["fl_lua_fn_map_n"] = true, ["__fl_saved_frame"] = true, ["__fl_frame_ret"] = true,
        ["kNil"] = true, ["kTrue"] = true, ["kFalse"] = true, ["__fakelua_init"] = true,
    }
    local all_funcs = {}
    local file_funcs = {}
    local chunk_const_names = {}
    local chunk_consts = {}

    local function sanitize(name)
        local out = {}
        for i = 1, #name do
            local b = string.byte(name, i)
            if (b >= 65 and b <= 90) or (b >= 97 and b <= 122) or (b >= 48 and b <= 57) or b == 95 then
                out[#out + 1] = string.sub(name, i, i)
            else
                out[#out + 1] = "_"
            end
        end
        return table.concat(out)
    end

    local function alloc_cname(base)
        if used_cnames[base] == nil then
            used_cnames[base] = true
            return base
        end
        local n = 2
        while used_cnames[base .. "_" .. tostring(n)] ~= nil do
            n = n + 1
        end
        local name = base .. "_" .. tostring(n)
        used_cnames[name] = true
        return name
    end

    local function new_binding(name, kind, owner_ctx)
        next_binding_id = next_binding_id + 1
        local b = {
            name = name,
            id = next_binding_id,
            kind = kind,
            boxed = false,
            funcnode = nil,
        }
        local san = sanitize_c_ident(name)
        if kind == "filelocal" then
            b.cname = alloc_cname(san)
        else
            if owner_ctx ~= nil and owner_ctx.c_ident_map ~= nil then
                if owner_ctx.c_ident_map[name] == nil then
                    local cand = san
                    local n = 0
                    while owner_ctx.c_ident_used[cand] ~= nil do
                        n = n + 1
                        cand = san .. "_" .. tostring(n)
                    end
                    owner_ctx.c_ident_used[cand] = true
                    owner_ctx.c_ident_map[name] = cand
                    b.cname = cand
                else
                    local sbase = "flua_s_" .. san
                    local n = 0
                    local cand
                    repeat
                        n = n + 1
                        cand = sbase .. "_" .. tostring(n)
                    until owner_ctx.c_ident_used[cand] == nil
                    owner_ctx.c_ident_used[cand] = true
                    b.cname = cand
                end
            else
                b.cname = alloc_cname("flua_v_" .. san)
            end
            b.boxname = "__box_" .. san .. "_" .. tostring(next_binding_id)
        end
        return b
    end

    local function func_params_count(funcnode)
        local n = #funcnode.params
        if funcnode.vararg then
            n = n + 1
        end
        return n
    end

    local function ensure_upvalue(from_ctx, owner_ctx, binding)
        local existing = from_ctx.upvalue_by_binding[binding.id]
        if existing ~= nil then
            return existing
        end
        local entry = { binding = binding }
        local parent = from_ctx.parent
        if parent == owner_ctx then
            entry.from_kind = "local"
        else
            entry.from_kind = "upvalue"
            entry.from_index = ensure_upvalue(parent, owner_ctx, binding)
        end
        from_ctx.upvalues[#from_ctx.upvalues + 1] = entry
        local idx = #from_ctx.upvalues - 1
        from_ctx.upvalue_by_binding[binding.id] = idx
        return idx
    end

    local walk_block
    local walk_stmt
    local walk_exp
    local walk_function
    local regsim_check

    -- 有效模块根：opts.roots 给定时以宿主构建实际注册的根为准（minimal 下可选模块缺席），
    -- 否则用编译器内置全量根表。
    local function is_effective_root(name)
        if opts ~= nil and opts.roots ~= nil then
            return opts.roots[name] == true
        end
        return known_native_roots[name] == true
    end

    local function resolve_name(ctx, name)
        local cur = ctx
        while cur ~= nil do
            if cur.is_chunk then
                local b = cur.file_scope[name]
                if b ~= nil then
                    return { kind = "filelocal", binding = b }
end
                local f = file_funcs[name]
                if f ~= nil then
                    return { kind = "filefunc", func = f }
end
                return nil
            end
            local scopes = cur.scopes
            for si = #scopes, 1, -1 do
                local b = scopes[si][name]
                if b ~= nil then
                    if cur == ctx then
                        return { kind = "local", binding = b }
                    end
                    b.boxed = true
                    local idx = ensure_upvalue(ctx, cur, b)
                    return { kind = "upvalue", index = idx, binding = b }
end
            end
            cur = cur.parent
        end
        return nil
    end

    local function resolve_ident(ctx, node, is_write)
        local ref = resolve_name(ctx, node.name)
        if ref == nil then
            if node.name == "_VERSION" then
                -- 种子编译期常量：_VERSION == "Fakelua " .. FAKELUA_VERSION_STRING
                node.ref = { kind = "version" }
                return node.ref
            end
            if known_native_funcs[node.name] then
                node.ref = { kind = "native", name = node.name }
                return node.ref
            end
            if is_effective_root(node.name) then
                node.ref = { kind = "nativeroot", name = node.name }
                return node.ref
            end
            local sym = nil
            if opts ~= nil and opts.symbols ~= nil then
                sym = opts.symbols[node.name]
            end
            if sym == "func" then
                node.ref = { kind = "native", name = node.name }
                return node.ref
            end
            if sym == "root" then
                node.ref = { kind = "nativeroot", name = node.name }
                return node.ref
            end
            if sym == "value" then
                -- 宿主注册名作值：与种子一致按值位置报 native function cannot be used
                -- as a value（调用位走按名派发，见 ref_fragment 的报错）
                node.ref = { kind = "native", name = node.name }
                return node.ref
            end
            if is_write then
                error("SemanticAnalysis check failed, undeclared variable '" .. node.name .. "' on the left side of assignment; fakelua has no implicit globals, declare it with 'local' before assigning at " .. tostring(node.line) .. ":" .. tostring(node.col))
            end
            error("SemanticAnalysis check failed, unknown variable '" .. node.name .. "'; fakelua has no implicit globals, declare it with 'local' first at " .. tostring(node.line) .. ":" .. tostring(node.col))
        end
        if is_write then
            if ref.kind == "filelocal" then
                if ref.binding ~= nil and ref.binding.funcnode ~= nil then
                    error("cannot reassign file-level function '" .. node.name .. "' at " .. tostring(node.line) .. ":" .. tostring(node.col))
end
                error("cannot reassign file-level constant '" .. node.name .. "' at " .. tostring(node.line) .. ":" .. tostring(node.col))
            end
            if ref.kind == "filefunc" then
                error("cannot reassign file-level function '" .. node.name .. "' at " .. tostring(node.line) .. ":" .. tostring(node.col))
            end
            if (ref.kind == "local" or ref.kind == "upvalue") and ref.binding ~= nil and ref.binding.const then
                error("attempt to assign to const variable '" .. node.name .. "' at " .. tostring(node.line) .. ":" .. tostring(node.col))
            end
        end
        node.ref = ref
        return ref
    end

    walk_function = function(parent_ctx, funcnode)
        local ctx = {
            parent = parent_ctx,
            scopes = { {} },
            upvalues = {},
            upvalue_by_binding = {},
            loop_depth = 0,
            label_frames = {},
            reg_live = 0,
            is_chunk = false,
            funcnode = funcnode,
            c_ident_map = {},
            c_ident_used = {},
        }
        if funcnode.cname == nil then
            next_func_seq = next_func_seq + 1
            funcnode.cname = "__fl_func_" .. tostring(next_func_seq)
        end
        if funcnode.display_name == nil then
            funcnode.display_name = "(anonymous)"
        end
        local info = {
            cname = funcnode.cname,
            params = {},
            vararg = funcnode.vararg,
            ctx = ctx,
        }
        funcnode.info = info
        all_funcs[#all_funcs + 1] = funcnode
        if #funcnode.params > 32 then
            error("function input parameters exceed limit 32, got " .. tostring(#funcnode.params) .. " at " .. tostring(funcnode.line) .. ":" .. tostring(funcnode.col))
        end
        if funcnode.vararg then
            ctx.vararg_binding = new_binding("...", "param", ctx)
            ctx.vararg_binding.funcnode = nil
        end
        local seen_params = {}
        for i = 1, #funcnode.params do
            if seen_params[funcnode.params[i]] and funcnode.params[i] ~= "_" then
                error("the param name is duplicated: " .. funcnode.params[i] .. " at " .. tostring(funcnode.line) .. ":" .. tostring(funcnode.col))
            end
            if chunk_const_names[funcnode.params[i]] and funcnode.params[i] ~= "_" then
                error("the param name is duplicated: " .. funcnode.params[i] .. " at " .. tostring(funcnode.line) .. ":" .. tostring(funcnode.col))
            end
            seen_params[funcnode.params[i]] = true
            local b = new_binding(funcnode.params[i], "param", ctx)
            b.funcnode = nil
            ctx.scopes[1][funcnode.params[i]] = b
            info.params[#info.params + 1] = b
        end
        walk_block(ctx, funcnode.block, false)
        regsim_check(funcnode)
        return ctx
    end

    local function walk_block_scoped(ctx, stmts)
        ctx.scopes[#ctx.scopes + 1] = {}
        local saved_regs = ctx.reg_live
        walk_block(ctx, stmts, false)
        ctx.scopes[#ctx.scopes] = nil
        ctx.reg_live = saved_regs
    end

    walk_block = function(ctx, stmts, new_scope)
        if new_scope then
            ctx.scopes[#ctx.scopes + 1] = {}
        end
        -- 标签帧（与种子 CollectBlockLabels 对齐）：只收集本块直属 label，
        -- 重复定义在本块内报错；goto 可见域是所有祖先块的帧。
        local frame = { labels = {}, stmts = stmts, cur = 0 }
        for i = 1, #stmts do
            local st = stmts[i]
            if st.tag == "label" then
                if frame.labels[st.name] ~= nil then
                    error("label '" .. st.name .. "' already defined at " .. tostring(st.line) .. ":" .. tostring(st.col))
end
                frame.labels[st.name] = { node = st, index = i }
            end
        end
        ctx.label_frames[#ctx.label_frames + 1] = frame
        -- return 必须在块末（种子语义错误）；continue 跳过其后局部声明同 goto 规则
        for i = 1, #stmts do
            if stmts[i].tag == "return" and i < #stmts then
                error("'return' must be the last statement in a block at " .. tostring(stmts[i].line) .. ":" .. tostring(stmts[i].col))
            end
        end
        local function collect_continues(list, out)
            for i = 1, #list do
                local st = list[i]
                if st.tag == "continue" then
                    out[#out + 1] = st
                elseif st.tag == "if" then
                    for j = 1, #st.clauses do
                        collect_continues(st.clauses[j].block, out)
                    end
                    if st.else_block ~= nil then
                        collect_continues(st.else_block, out)
                    end
                elseif st.tag == "do" then
                    collect_continues(st.block, out)
end
            end
        end
        for i = 1, #stmts do
            local conts = {}
            collect_continues({ stmts[i] }, conts)
            if #conts > 0 then
                for j = i + 1, #stmts do
                    if stmts[j].tag == "local" or stmts[j].tag == "localfunc" then
                        local c0 = conts[1]
                        error("'continue' jumps over local variable declaration at " .. tostring(c0.line) .. ":" .. tostring(c0.col))
                    end
end
            end
        end
        for i = 1, #stmts do
            frame.cur = i
            walk_stmt(ctx, stmts[i])
        end
        ctx.label_frames[#ctx.label_frames] = nil
        if new_scope then
            ctx.scopes[#ctx.scopes] = nil
        end
    end

    local function is_expandable(node)
        return node.tag == "call" or node.tag == "vararg"
    end

    local function check_call_arity(node)
        local func = node.func
        if node.method ~= nil then
            return
        end
        if func.tag ~= "ident" or func.ref == nil then
            return
        end
        local target_func = nil
        local display_name = func.name
        if func.ref.kind == "filefunc" then
            target_func = func.ref.func
        elseif (func.ref.kind == "local" or func.ref.kind == "upvalue" or func.ref.kind == "filelocal") and func.ref.binding ~= nil then
            target_func = func.ref.binding.funcnode
            if func.ref.kind == "upvalue" then
                target_func = func.ref.binding.funcnode
            end
        end
        if target_func == nil or target_func.vararg then
            return
        end
        local nargs = #node.args
        if nargs > 0 and is_expandable(node.args[nargs]) then
            return
        end
        local expected = #target_func.params
        if nargs ~= expected then
            error("wrong number of arguments to '" .. display_name .. "': expected " .. tostring(expected) .. ", got " .. tostring(nargs) .. " at " .. tostring(node.line) .. ":" .. tostring(node.col))
        end
    end

    local known_module_constants = {
        ["math.pi"] = true, ["math.huge"] = true,
        ["math.maxinteger"] = true, ["math.mininteger"] = true,
        ["utf8.charpattern"] = true, ["string.charpattern"] = true,
        -- Lua 5.4 标准流文件对象（非函数），种子编译器编译为内部取值函数调用
        ["io.stdin"] = true, ["io.stdout"] = true, ["io.stderr"] = true,
    }
    local function walk_callee(ctx, node)
        if node.tag == "ident" then
            resolve_ident(ctx, node, false)
        elseif node.tag == "field" then
            walk_callee(ctx, node.obj)
        else
            walk_exp(ctx, node)
        end
    end
    walk_exp = function(ctx, node)
        local tag = node.tag
        if tag == "ident" then
            resolve_ident(ctx, node, false)
            if node.ref ~= nil and node.ref.kind == "native" then
                error("native function '" .. node.name .. "' cannot be used as a value; fakelua dispatches native calls by name at compile time, call it directly or wrap it in a Lua function at " .. tostring(node.line) .. ":" .. tostring(node.col))
            end
        elseif tag == "field" then
            walk_callee(ctx, node.obj)
            local parts = { node.name }
            local cur = node.obj
            local is_dot = true
            while cur.tag == "field" do
                parts[#parts + 1] = cur.name
                cur = cur.obj
            end
            if cur.tag == "ident" and cur.ref ~= nil and cur.ref.kind == "nativeroot" then
                local rev = { cur.name }
                for idx = #parts, 1, -1 do
                    rev[#rev + 1] = parts[idx]
                end
                local full = table.concat(rev, ".")
                local is_native_fn = false
                if opts ~= nil and opts.symbols ~= nil then
                    is_native_fn = (opts.symbols[full] == "func")
                else
                    is_native_fn = not known_module_constants[full]
                end
                if is_native_fn then
                    error("native function '" .. full .. "' cannot be used as a value; fakelua dispatches native calls by name at compile time, call it directly or wrap it in a Lua function at " .. tostring(node.line) .. ":" .. tostring(node.col))
                end
            end
        elseif tag == "index" then
            walk_exp(ctx, node.obj)
            walk_exp(ctx, node.key)
        elseif tag == "paren" then
            walk_exp(ctx, node.e)
        elseif tag == "call" then
            if node.func.tag == "ident" and node.func.name == "FAKELUA_SET_TABLE" and #node.args ~= 3 then
                error("FAKELUA_SET_TABLE expects exactly 3 arguments at " .. tostring(node.line) .. ":" .. tostring(node.col))
            end
            -- 调用位动态派发豁免（与种子 CheckUndeclaredVars exempt_vars 对齐）：
            -- f(...) / a.b.c(...) 点号链根名未声明时放行，运行时按名派发；
            -- 冒号方法调用的接收者仍须声明，索引链 a[1].f() 的 a 仍须声明（链中遇 index 即停）。
            local dynamic_root = nil
            if node.method == nil then
                local root = node.func
                local is_dot_chain = true
                while root.tag == "field" do
                    root = root.obj
end
                if root.tag == "ident" and root ~= node.func and node.func.tag == "index" then
                    is_dot_chain = false
end
                if ctx.in_chunk_init and root.tag == "ident" and node.func.tag == "field" and known_native_roots[root.name] and not is_effective_root(root.name) then
                    local chain_parts = {}
                    local cur = node.func
                    while cur.tag == "field" do
                        chain_parts[#chain_parts + 1] = cur.name
                        cur = cur.obj
                    end
                    local rev = { cur.name }
                    for i = #chain_parts, 1, -1 do
                        rev[#rev + 1] = chain_parts[i]
                    end
                    error("FakeluaCallByName: function '" .. table.concat(rev, ".") .. "' not found at " .. tostring(node.line) .. ":" .. tostring(node.col))
end
                if root.tag == "ident" and (node.func.tag == "ident" or node.func.tag == "field") and is_dot_chain then
                    if resolve_name(ctx, root.name) == nil and not known_native_funcs[root.name] and not is_effective_root(root.name) then
                        local sym = nil
                        if opts ~= nil and opts.symbols ~= nil then
                            sym = opts.symbols[root.name]
                        end
                        if sym == nil then
                            dynamic_root = root
                        end
                    end
end
            end
            if dynamic_root ~= nil then
                dynamic_root.ref = { kind = "dynamic", name = dynamic_root.name }
            elseif node.method == nil then
                walk_callee(ctx, node.func)
            else
                walk_exp(ctx, node.func)
            end
            for i = 1, #node.args do
                walk_exp(ctx, node.args[i])
            end
            check_call_arity(node)
        elseif tag == "func" then
            walk_function(ctx, node)
        elseif tag == "table" then
            local seen_keys = {}
            for i = 1, #node.fields do
                local f = node.fields[i]
                if f.key ~= nil then
                    walk_exp(ctx, f.key)
end
                walk_exp(ctx, f.value)
                local dup_key = nil
                if f.fieldname ~= nil then
                    dup_key = f.fieldname
                elseif f.key ~= nil and f.key.tag == "string" then
                    dup_key = parser.decode_string_raw(f.key.raw)
                elseif f.key ~= nil and f.key.tag == "number" then
                    dup_key = tostring(tonumber(f.key.text))
end
                if dup_key ~= nil then
                    if seen_keys[dup_key] then
                        error("duplicate key in table constructor: " .. dup_key .. " at " .. tostring(node.line) .. ":" .. tostring(node.col))
                    end
                    seen_keys[dup_key] = true
end
            end
        elseif tag == "binop" then
            if opts ~= nil and opts.mode == "kernel" and node.op == "/" then
                error("float division '/' is forbidden in --mode=kernel at " .. tostring(node.line) .. ":" .. tostring(node.col))
            end
            walk_exp(ctx, node.l)
            walk_exp(ctx, node.r)
        elseif tag == "unop" then
            walk_exp(ctx, node.e)
        elseif tag == "vararg" then
            if ctx.is_chunk then
                error("... is not supported at " .. tostring(node.line) .. ":" .. tostring(node.col))
            end
            -- 内层非 vararg 函数可捕获外层函数的 ...（种子语义）：沿 ctx 链找
            -- 第一个 vararg_binding 的拥有者，本函数拥有则直读、中间层走 upvalue 盒。
            local owner = ctx
            while owner ~= nil and owner.vararg_binding == nil do
                owner = owner.parent
            end
            if owner == nil then
                error("cannot use '...' outside a vararg function at " .. tostring(node.line) .. ":" .. tostring(node.col))
            elseif owner == ctx then
                node.ref = { kind = "vararg" }
            else
                local b = owner.vararg_binding
                b.boxed = true
                local idx = ensure_upvalue(ctx, owner, b)
                node.ref = { kind = "upvalue", index = idx, binding = b }
            end
        elseif tag == "number" then
            if opts ~= nil and opts.mode == "kernel" and is_float_literal(node.text) then
                error("floating-point literal is forbidden in --mode=kernel at " .. tostring(node.line) .. ":" .. tostring(node.col))
            end
            -- 数值字面量无引用要解析
        elseif tag == "string" or tag == "nil" or tag == "true" or tag == "false" then
            -- 字面量无引用要解析
        else
            error("unsupported expression " .. tostring(tag))
        end
    end

    -- 文件级常量求值（种子 const 表构建时对文件级 local 初值求值，类型错误在编译期即报）：
    -- 只追踪字面量与纯常量表达式（ident 仅指已登记的文件级常量），其余返回 nil 表示非 const。
    -- 运算规则与种子运行时 Op* 一致：字符串不参与算术强转、位运算要求整数表示、
    -- 比较只认数值（==/~= 除外）、# 只认字符串、.. 只认字符串/数值。
    local function const_fail(msg, node)
        error(msg .. " at " .. tostring(node.line) .. ":" .. tostring(node.col))
    end

    local function const_truthy(cv)
        return not (cv.kind == "nil" or (cv.kind == "bool" and not cv.value))
    end

    local function const_to_int(cv, node)
        if cv.kind == "int" then
            return cv.value
        elseif cv.kind == "float" then
            if cv.value ~= math.floor(cv.value) then
                const_fail("number has no integer representation", node)
            end
            return math.tointeger(cv.value)
        elseif cv.kind == "string" or cv.kind == "bool" or cv.kind == "nil" then
            const_fail("attempt to perform bitwise operation on non-numeric value", node)
        end
        return nil
    end

    local eval_const
    eval_const = function(node)
        local tag = node.tag
        if tag == "number" then
            local v = tonumber(node.text)
            if v == nil then
                return nil
            end
            if math.type(v) == "integer" then
                return { kind = "int", value = v }
            end
            return { kind = "float", value = v }
        elseif tag == "string" then
            return { kind = "string", value = parser.decode_string_raw(node.raw) }
        elseif tag == "nil" then
            return { kind = "nil", value = nil }
        elseif tag == "true" then
            return { kind = "bool", value = true }
        elseif tag == "false" then
            return { kind = "bool", value = false }
        elseif tag == "ident" then
            return chunk_consts[node.name]
        elseif tag == "paren" then
            return eval_const(node.e)
        elseif tag == "unop" then
            local cv = eval_const(node.e)
            if cv == nil then
                return nil
            end
            if node.op == "not" then
                return { kind = "bool", value = not const_truthy(cv) }
            elseif node.op == "#" then
                if cv.kind ~= "string" then
                    const_fail("attempt to get length of a non-string/table value", node)
end
                return { kind = "int", value = #cv.value }
            elseif node.op == "-" then
                if cv.kind ~= "int" and cv.kind ~= "float" then
                    const_fail("attempt to perform arithmetic on non-numeric value", node)
end
                return { kind = cv.kind, value = -cv.value }
            elseif node.op == "~" then
                return { kind = "int", value = ~const_to_int(cv, node) }
            end
            return nil
        elseif tag == "binop" then
            local op = node.op
            if op == "and" then
                local lv = eval_const(node.l)
                if lv == nil then
                    return nil
end
                if not const_truthy(lv) then
                    return lv
end
                return eval_const(node.r)
            elseif op == "or" then
                local lv = eval_const(node.l)
                if lv == nil then
                    return nil
end
                if const_truthy(lv) then
                    return lv
end
                return eval_const(node.r)
            end
            local lv = eval_const(node.l)
            local rv = eval_const(node.r)
            if lv == nil or rv == nil then
                return nil
            end
            local lnum = lv.kind == "int" or lv.kind == "float"
            local rnum = rv.kind == "int" or rv.kind == "float"
            if op == "==" or op == "~=" then
                local eq = false
                if lnum and rnum then
                    eq = lv.value == rv.value
                elseif lv.kind == rv.kind then
                    eq = lv.value == rv.value
end
                if op == "~=" then
                    eq = not eq
end
                return { kind = "bool", value = eq }
            elseif op == ".." then
                if not ((lv.kind == "string" or lnum) and (rv.kind == "string" or rnum)) then
                    const_fail("attempt to concatenate a non-string value", node)
end
                return { kind = "string", value = tostring(lv.value) .. tostring(rv.value) }
            elseif op == "&" or op == "|" or op == "~" or op == "<<" or op == ">>" then
                local li = const_to_int(lv, node)
                local ri = const_to_int(rv, node)
                local res = nil
                if op == "&" then
                    res = li & ri
                elseif op == "|" then
                    res = li | ri
                elseif op == "~" then
                    -- 避开种子 typed-xor 发射（C 异或须为 ^，种子某条数值路径误发 ~）：a^b == (a|b)-(a&b)
                    res = (li | ri) - (li & ri)
                elseif op == "<<" then
                    res = li << ri
                else
                    -- Lua 5.4 右移是逻辑移位；AOT 编译后的 Lua >> 是算术移位，这里显式做逻辑移位。
                    if ri >= 64 or ri <= -64 then
                        res = 0
                    elseif ri < 0 then
                        res = li << (-ri)
                    elseif ri == 0 then
                        res = li
                    else
                        res = (li >> ri) & ((1 << (64 - ri)) - 1)
                    end
end
                return { kind = "int", value = res }
            elseif op == "<" or op == "<=" or op == ">" or op == ">=" then
                if not (lnum and rnum) then
                    const_fail("attempt to perform arithmetic on non-numeric value", node)
end
                local res = false
                if op == "<" then
                    res = lv.value < rv.value
                elseif op == "<=" then
                    res = lv.value <= rv.value
                elseif op == ">" then
                    res = lv.value > rv.value
                else
                    res = lv.value >= rv.value
end
                return { kind = "bool", value = res }
            else
                if not (lnum and rnum) then
                    const_fail("attempt to perform arithmetic on non-numeric value", node)
end
                if lv.kind == "int" and rv.kind == "int" and op ~= "/" and op ~= "^" then
                    if op == "+" then
                        return { kind = "int", value = lv.value + rv.value }
                    elseif op == "-" then
                        return { kind = "int", value = lv.value - rv.value }
                    elseif op == "*" then
                        return { kind = "int", value = lv.value * rv.value }
                    elseif op == "//" then
                        if rv.value == 0 then
                            const_fail("floor division by zero", node)
                        end
                        return { kind = "int", value = lv.value // rv.value }
                    elseif op == "%" then
                        if rv.value == 0 then
                            const_fail("modulo by zero", node)
                        end
                        return { kind = "int", value = lv.value % rv.value }
                    end
end
                local lf = lv.value + 0.0
                local rf = rv.value + 0.0
                local res = nil
                if op == "+" then
                    res = lf + rf
                elseif op == "-" then
                    res = lf - rf
                elseif op == "*" then
                    res = lf * rf
                elseif op == "/" then
                    res = lf / rf
                elseif op == "//" then
                    res = lf // rf
                elseif op == "%" then
                    res = lf % rf
                elseif op == "^" then
                    res = lf ^ rf
end
                return { kind = "float", value = res }
            end
        end
        return nil
    end

    walk_stmt = function(ctx, stmt)
        local tag = stmt.tag
        if tag == "local" then
            if stmt.attrs ~= nil then
                for i = 1, #stmt.attrs do
                    local at = stmt.attrs[i]
                    if at ~= "" and at ~= "const" and at ~= "close" then
                        error("unknown attribute '" .. at .. "' at " .. tostring(stmt.line) .. ":" .. tostring(stmt.col))
                    end
end
            end
            if ctx.is_chunk then
                -- 文件级 local（与种子 CheckUnsupportedSyntax 对齐）：必须初始化、
                -- 名字数与表达式数须匹配（末尾为调用且名字多于表达式时允许展开），
                -- 重复声明文件级常量报错（AnalyzeGlobalConstNames）。
                if #stmt.exps == 0 then
                    error("global constant must be initialized at " .. tostring(stmt.line) .. ":" .. tostring(stmt.col))
end
                local last_is_func = stmt.exps[#stmt.exps].tag == "call"
                if #stmt.names ~= #stmt.exps and not (last_is_func and #stmt.names > #stmt.exps) then
                    error("local variable count " .. tostring(#stmt.names) .. " not match expression count " .. tostring(#stmt.exps) .. " at " .. tostring(stmt.line) .. ":" .. tostring(stmt.col))
end
            else
            end
            if ctx.is_chunk then
                ctx.in_chunk_init = true
            end
            for i = 1, #stmt.exps do
                walk_exp(ctx, stmt.exps[i])
            end
            ctx.in_chunk_init = nil
            stmt.bindings = {}
            local scope = ctx.scopes[#ctx.scopes]
            if ctx.is_chunk then
                for i = 1, #stmt.names do
                    if ctx.file_scope[stmt.names[i]] ~= nil and stmt.names[i] ~= "_" then
                        error("duplicate global const variable: " .. stmt.names[i] .. " at " .. tostring(stmt.line) .. ":" .. tostring(stmt.col))
                    end
                    local b = new_binding(stmt.names[i], "filelocal", ctx)
                    if stmt.exps[i] ~= nil and stmt.exps[i].tag == "func" then
                        b.funcnode = stmt.exps[i]
                        stmt.exps[i].cname = alloc_cname("flua_fn_" .. sanitize_c_ident(stmt.names[i]))
                        stmt.exps[i].lua_bare = stmt.names[i]
                        if chunk.package ~= nil and chunk.package ~= "" then
                            stmt.exps[i].display_name = chunk.package .. "." .. stmt.names[i]
                        else
                            stmt.exps[i].display_name = stmt.names[i]
                        end
                    end
                    if stmt.attrs ~= nil and stmt.attrs[i] == "const" then
                        b.const = true
                        -- <const> + 复杂初值：种子预处理生成 init 赋值后触发 const 赋值校验
                        local e0 = stmt.exps[i]
                        if e0 ~= nil and (e0.tag == "table" or e0.tag == "binop" or e0.tag == "unop" or e0.tag == "call" or e0.tag == "field" or e0.tag == "index" or e0.tag == "ident") then
                            error("attempt to assign to const variable '" .. stmt.names[i] .. "' at " .. tostring(stmt.line) .. ":" .. tostring(stmt.col))
                        end
                    end
                    if stmt.exps[i] ~= nil then
                        chunk_consts[stmt.names[i]] = eval_const(stmt.exps[i])
                    end
                    ctx.file_scope[stmt.names[i]] = b
                    stmt.bindings[#stmt.bindings + 1] = b
end
            else
                for i = 1, #stmt.names do
                    if chunk_const_names[stmt.names[i]] and stmt.names[i] ~= "_" then
                        error("local variable conflicts with global constant: " .. stmt.names[i] .. " at " .. tostring(stmt.line) .. ":" .. tostring(stmt.col))
                    end
                    local b = new_binding(stmt.names[i], "local", ctx)
                    if stmt.exps[i] ~= nil and stmt.exps[i].tag == "func" then
                        b.funcnode = stmt.exps[i]
                    end
                    if stmt.attrs ~= nil and stmt.attrs[i] == "const" then
                        b.const = true
                    end
                    scope[stmt.names[i]] = b
                    stmt.bindings[#stmt.bindings + 1] = b
end
            end
        elseif tag == "localfunc" then
            local b
            if ctx.is_chunk then
                -- 预注册的文件级 local function 复用同一绑定，前向引用才能落到本文件函数。
                b = stmt.pre_binding
                if b == nil then
                    b = new_binding(stmt.name, "filelocal", ctx)
                    ctx.file_scope[stmt.name] = b
                end
                if stmt.func.cname == nil then
                    stmt.func.cname = alloc_cname("flua_fn_" .. sanitize_c_ident(stmt.name))
                end
                stmt.func.lua_bare = stmt.name
            else
                b = new_binding(stmt.name, "local", ctx)
                ctx.scopes[#ctx.scopes][stmt.name] = b
            end
            b.funcnode = stmt.func
            stmt.binding = b
            -- 与种子 LuaCallFrameName(at_file_scope) 对齐：文件级 local function 带 package 前缀
            if ctx.is_chunk and chunk.package ~= nil and chunk.package ~= "" then
                stmt.func.display_name = chunk.package .. "." .. stmt.name
            else
                stmt.func.display_name = stmt.name
            end
            walk_function(ctx, stmt.func)
        elseif tag == "funcdef" then
            if ctx.is_chunk then
                walk_function(ctx, stmt.func)
            else
                -- 与种子 CheckNode(Function) 对齐：非文件级命名函数语句一律拒绝
                -- （种子的方法定义只在语法层存在，语义层不放行块级 function 语句）
                error("named function statement is not allowed here; fakelua has no implicit globals, use 'local function name(...)' or assign a function expression to a local at " .. tostring(stmt.line) .. ":" .. tostring(stmt.col))
            end
        elseif tag == "assign" then
            -- 与种子 PreprocessSplitAssigns 对齐：目标数与表达式数须匹配，
            -- 末尾为调用/vararg 且目标多于表达式时允许展开。
            local last = stmt.exps[#stmt.exps]
            local last_expand = last ~= nil and (last.tag == "call" or last.tag == "vararg")
            if #stmt.targets ~= #stmt.exps and not (last_expand and #stmt.targets > #stmt.exps) then
                error("PreprocessSplitAssigns: assign stmt var count " .. tostring(#stmt.targets) .. " not match exp count " .. tostring(#stmt.exps) .. " at " .. tostring(stmt.line) .. ":" .. tostring(stmt.col))
            end
            for i = 1, #stmt.exps do
                walk_exp(ctx, stmt.exps[i])
            end
            for i = 1, #stmt.targets do
                local t = stmt.targets[i]
                if t.tag == "ident" then
                    resolve_ident(ctx, t, true)
                else
                    walk_exp(ctx, t)
end
            end
        elseif tag == "callstmt" then
            walk_exp(ctx, stmt.call)
        elseif tag == "if" then
            for i = 1, #stmt.clauses do
                walk_exp(ctx, stmt.clauses[i].cond)
                walk_block_scoped(ctx, stmt.clauses[i].block)
            end
            if stmt.else_block ~= nil then
                walk_block_scoped(ctx, stmt.else_block)
            end
        elseif tag == "while" then
            walk_exp(ctx, stmt.cond)
            ctx.loop_depth = ctx.loop_depth + 1
            walk_block_scoped(ctx, stmt.block)
            ctx.loop_depth = ctx.loop_depth - 1
        elseif tag == "repeat" then
            ctx.loop_depth = ctx.loop_depth + 1
            ctx.scopes[#ctx.scopes + 1] = {}
            local saved_regs = ctx.reg_live
            walk_block(ctx, stmt.block, false)
            walk_exp(ctx, stmt.cond)
            ctx.scopes[#ctx.scopes] = nil
            ctx.reg_live = saved_regs
            ctx.loop_depth = ctx.loop_depth - 1
        elseif tag == "do" then
            walk_block_scoped(ctx, stmt.block)
        elseif tag == "fornum" then
            if stmt.step ~= nil and stmt.step.tag == "number" and tonumber(stmt.step.text) == 0 then
                error("'for' step is zero at " .. tostring(stmt.line) .. ":" .. tostring(stmt.col))
            end
            walk_exp(ctx, stmt.init)
            walk_exp(ctx, stmt.limit)
            if stmt.step ~= nil then
                walk_exp(ctx, stmt.step)
            end
            ctx.scopes[#ctx.scopes + 1] = {}
            local saved_regs = ctx.reg_live
            local b = new_binding(stmt.var, "local", ctx)
            ctx.scopes[#ctx.scopes][stmt.var] = b
            stmt.binding = b
            ctx.loop_depth = ctx.loop_depth + 1
            walk_block(ctx, stmt.block, false)
            ctx.loop_depth = ctx.loop_depth - 1
            ctx.scopes[#ctx.scopes] = nil
            ctx.reg_live = saved_regs
        elseif tag == "forin" then
            for i = 1, #stmt.exps do
                walk_exp(ctx, stmt.exps[i])
            end
            ctx.scopes[#ctx.scopes + 1] = {}
            local saved_regs = ctx.reg_live
            stmt.bindings = {}
            for i = 1, #stmt.names do
                local b = new_binding(stmt.names[i], "local", ctx)
                ctx.scopes[#ctx.scopes][stmt.names[i]] = b
                stmt.bindings[#stmt.bindings + 1] = b
            end
            ctx.loop_depth = ctx.loop_depth + 1
            walk_block(ctx, stmt.block, false)
            ctx.loop_depth = ctx.loop_depth - 1
            ctx.scopes[#ctx.scopes] = nil
            ctx.reg_live = saved_regs
        elseif tag == "return" then
            for i = 1, #stmt.exps do
                walk_exp(ctx, stmt.exps[i])
            end
        elseif tag == "goto" then
            local found = nil
            local found_frame = nil
            for fi = #ctx.label_frames, 1, -1 do
                local fr = ctx.label_frames[fi]
                if fr.labels[stmt.name] ~= nil then
                    found = fr.labels[stmt.name]
                    found_frame = fr
                    break
end
            end
            if found == nil then
                error("goto target '" .. stmt.name .. "' not found at " .. tostring(stmt.line) .. ":" .. tostring(stmt.col))
            end
            stmt.label_frame = found_frame
            stmt.label_node = found.node
            -- 向前跳过局部变量声明（与种子 check_skip_locals 对齐：from < lp <= label_pos 报错）
            if found.index > found_frame.cur then
                for li = found_frame.cur + 1, found.index do
                    local st = found_frame.stmts[li]
                    if st.tag == "local" or st.tag == "localfunc" then
                        error("goto '" .. stmt.name .. "' jumps over local variable declaration at " .. tostring(stmt.line) .. ":" .. tostring(stmt.col))
                    end
end
            end
        elseif tag == "label" then
            -- 标签定义本身无语义动作（收集在 walk_block 入口完成）
        elseif tag == "break" then
            if ctx.loop_depth == 0 then
                error("'break' statement not inside a loop at " .. tostring(stmt.line) .. ":" .. tostring(stmt.col))
            end
        elseif tag == "continue" then
            if ctx.loop_depth == 0 then
                error("continue outside loop at " .. tostring(stmt.line) .. ":" .. tostring(stmt.col))
            end
        elseif tag == "empty" then
            -- 空语句
        else
            error("unsupported statement " .. tostring(tag))
        end
    end

    -- 寄存器峰值模拟（种子 RegisterPeakChecker 的分配模型复刻）：
    -- AllocLocal/AllocReg 双计数器、语句间临时槽不释放（仅 call 语句与块尾 FreeTo）、
    -- LoadLocal 同函数槽位零分配、call 按 callee 在实参后求值 + placement 拷贝、
    -- 多赋值按种子预处理展开合成临时局部。超过 255 号槽位报同款错误。
    regsim_check = function(funcnode)
        local sctx = { stack = 0, local_top = 0 }
        local sim_exp
        local sim_stmt
        local sim_block
        local function alloc_reg(node)
            if sctx.stack < sctx.local_top then
                sctx.stack = sctx.local_top
            end
            local r = sctx.stack
            sctx.stack = sctx.stack + 1
            if r > 255 then
                error("function uses too many registers at " .. tostring(node.line) .. ":" .. tostring(node.col))
            end
        end
        local function alloc_local(node)
            if sctx.local_top < sctx.stack then
                sctx.local_top = sctx.stack
            end
            local r = sctx.local_top
            sctx.local_top = sctx.local_top + 1
            sctx.stack = sctx.local_top
            if r > 255 then
                error("function uses too many registers at " .. tostring(node.line) .. ":" .. tostring(node.col))
            end
        end
        local function free_to(top)
            if top < sctx.local_top then
                top = sctx.local_top
            end
            sctx.stack = top
        end
        local function chain_root_kind(node)
            local cur = node
            while cur.tag == "field" do
                cur = cur.obj
            end
            if cur.tag == "ident" and cur.ref ~= nil then
                return cur.ref.kind
            end
            return nil
        end
        local function sim_call(node)
            if node.func.tag == "ident" and node.func.name == "FAKELUA_SET_TABLE" and #node.args >= 3 then
                sim_exp(node.args[1], false)
                sim_exp(node.args[2], false)
                sim_exp(node.args[3], false)
                alloc_reg(node)
                return
            end
            if node.method ~= nil then
                sim_exp(node.func, false)
                for i = 1, #node.args do
                    sim_exp(node.args[i], false)
end
                alloc_reg(node)
                alloc_reg(node)
                local base = sctx.stack
                for i = 1, #node.args + 2 do
                    alloc_reg(node)
end
                sctx.stack = base + 1
                return
            end
            for i = 1, #node.args do
                sim_exp(node.args[i], false)
            end
            local named = false
            local f = node.func
            if f.tag == "ident" and f.ref ~= nil and (f.ref.kind == "native" or f.ref.kind == "dynamic" or f.ref.kind == "filefunc" or f.ref.kind == "filelocal") then
                named = true
            elseif f.tag == "field" then
                local rk = chain_root_kind(f)
                if rk == "nativeroot" or rk == "dynamic" then
                    named = true
end
            end
            if named then
                local base = sctx.stack
                if #node.args == 0 then
                    alloc_reg(node)
                else
                    for i = 1, #node.args do
                        alloc_reg(node)
                    end
end
                sctx.stack = base + 1
            else
                sim_exp(node.func, false)
                local base = sctx.stack
                for i = 1, #node.args + 1 do
                    alloc_reg(node)
end
                sctx.stack = base + 1
            end
        end
        sim_exp = function(node, dest_given)
            local tag = node.tag
            if tag == "number" or tag == "string" or tag == "nil" or tag == "true" or tag == "false" then
                if not dest_given then
                    alloc_reg(node)
end
            elseif tag == "ident" then
                local rk = "local"
                if node.ref ~= nil then
                    rk = node.ref.kind
end
                if rk ~= "local" then
                    alloc_reg(node)
end
            elseif tag == "vararg" then
                if node.ref ~= nil and node.ref.kind ~= "upvalue" then
                    -- 本函数 vararg 槽直读，零分配
                else
                    alloc_reg(node)
end
            elseif tag == "paren" then
                sim_exp(node.e, dest_given)
            elseif tag == "field" then
                sim_exp(node.obj, false)
                alloc_reg(node)
                alloc_reg(node)
            elseif tag == "index" then
                sim_exp(node.obj, false)
                sim_exp(node.key, false)
                alloc_reg(node)
            elseif tag == "unop" then
                sim_exp(node.e, false)
                if not dest_given then
                    alloc_reg(node)
end
            elseif tag == "binop" then
                if node.op == "and" or node.op == "or" then
                    if not dest_given then
                        alloc_reg(node)
                    end
                    sim_exp(node.l, false)
                    sim_exp(node.r, false)
                else
                    sim_exp(node.l, false)
                    sim_exp(node.r, false)
                    if not dest_given then
                        alloc_reg(node)
                    end
end
            elseif tag == "func" then
                alloc_reg(node)
            elseif tag == "table" then
                alloc_reg(node)
                local saved = sctx.stack
                for i = 1, #node.fields do
                    local f = node.fields[i]
                    sim_exp(f.value, false)
                    if f.key ~= nil then
                        sim_exp(f.key, false)
                    else
                        alloc_reg(node)
                    end
                    free_to(saved)
end
            elseif tag == "call" then
                sim_call(node)
            end
        end
        local function sim_assign_target(target)
            if target.tag == "field" then
                sim_exp(target.obj, false)
                alloc_reg(target)
                alloc_reg(target)
            elseif target.tag == "index" then
                sim_exp(target.obj, false)
                sim_exp(target.key, false)
                alloc_reg(target)
            end
        end
        sim_block = function(stmts)
            local saved_local = sctx.local_top
            for i = 1, #stmts do
                sim_stmt(stmts[i])
            end
            sctx.local_top = saved_local
            sctx.stack = sctx.local_top
        end
        sim_stmt = function(stmt)
            local tag = stmt.tag
            if tag == "local" then
                for i = 1, #stmt.names do
                    alloc_local(stmt)
end
                for i = 1, #stmt.exps do
                    sim_exp(stmt.exps[i], true)
end
            elseif tag == "localfunc" then
                alloc_local(stmt)
            elseif tag == "assign" then
                local saved_stack = sctx.stack
                if #stmt.targets == 1 then
                    local t = stmt.targets[1]
                    if t.tag == "ident" and t.ref ~= nil and t.ref.kind == "local" then
                        sim_exp(stmt.exps[1], true)
                    else
                        sim_exp(stmt.exps[1], false)
                        sim_assign_target(t)
                    end
                else
                    for i = 1, #stmt.targets do
                        local t = stmt.targets[i]
                        if t.tag == "field" then
                            alloc_local(stmt)
                        elseif t.tag == "index" then
                            alloc_local(stmt)
                            alloc_local(stmt)
                        end
                    end
                    for i = 1, #stmt.targets do
                        alloc_local(stmt)
                    end
                    for i = 1, #stmt.exps do
                        sim_exp(stmt.exps[i], true)
                    end
                    for i = 1, #stmt.targets do
                        local t = stmt.targets[i]
                        if t.tag == "field" or t.tag == "index" then
                            -- 拆分后的单赋值经表赋值转换走 FAKELUA_SET_TABLE：三参全是合成局部槽（零分配），
                            -- 仅结果 LOADNIL 占 1 槽，call 语句尾释放
                            local saved1 = sctx.stack
                            alloc_reg(stmt)
                            free_to(saved1)
                        end
                    end
end
                free_to(saved_stack)
            elseif tag == "callstmt" then
                local saved = sctx.stack
                sim_exp(stmt.call, false)
                free_to(saved)
            elseif tag == "return" then
                for i = 1, #stmt.exps do
                    sim_exp(stmt.exps[i], false)
end
                if #stmt.exps > 1 then
                    for i = 1, #stmt.exps do
                        alloc_reg(stmt)
                    end
end
            elseif tag == "if" then
                for i = 1, #stmt.clauses do
                    local saved_c = sctx.stack
                    sim_exp(stmt.clauses[i].cond, false)
                    free_to(saved_c)
                    sim_block(stmt.clauses[i].block)
end
                if stmt.else_block ~= nil then
                    sim_block(stmt.else_block)
end
            elseif tag == "while" then
                local saved_c = sctx.stack
                sim_exp(stmt.cond, false)
                free_to(saved_c)
                sim_block(stmt.block)
            elseif tag == "repeat" then
                local saved_local = sctx.local_top
                for i = 1, #stmt.block do
                    sim_stmt(stmt.block[i])
end
                sim_exp(stmt.cond, false)
                sctx.local_top = saved_local
                sctx.stack = sctx.local_top
            elseif tag == "do" then
                sim_block(stmt.block)
            elseif tag == "fornum" then
                alloc_reg(stmt)
                alloc_reg(stmt)
                alloc_reg(stmt)
                sim_exp(stmt.init, true)
                sim_exp(stmt.limit, true)
                if stmt.step ~= nil then
                    sim_exp(stmt.step, true)
end
                alloc_local(stmt)
                sim_block(stmt.block)
            elseif tag == "forin" then
                for i = 1, #stmt.exps do
                    sim_exp(stmt.exps[i], false)
end
                for i = 1, 6 do
                    alloc_reg(stmt)
end
                for i = 1, #stmt.names do
                    alloc_local(stmt)
end
                sim_block(stmt.block)
            elseif tag == "funcdef" then
                -- 块级 funcdef 已在语义层拒绝，不会到达模拟
            end
        end
        for i = 1, #funcnode.params do
            alloc_local(funcnode)
        end
        sim_block(funcnode.block)
    end

    -- chunk 上下文（文件级伪函数）
    local chunk_ctx = {
        parent = nil,
        scopes = { {} },
        upvalues = {},
        upvalue_by_binding = {},
        loop_depth = 0,
        label_frames = {},
        is_chunk = true,
        funcnode = nil,
        file_scope = {},
    }
    chunk.ctx = chunk_ctx

    -- 文件级常量名全量预收集（种子 AnalyzeGlobalConstNames 先行全量扫描）：
    -- 函数参数/块级 local 与之同名即冲突（shadow/param duplicated 两条规则共用）。
    for i = 1, #chunk.stmts do
        local stmt = chunk.stmts[i]
        if stmt.tag == "local" then
            for j = 1, #stmt.names do
                chunk_const_names[stmt.names[j]] = true
            end
        end
    end

    -- 预注册文件级函数（允许相互递归/前向引用），C 名按声明序分配。
    -- 与种子 CheckUnsupportedSyntax 对齐：文件级不允许方法定义，函数名只允许一段。
    for i = 1, #chunk.stmts do
        local stmt = chunk.stmts[i]
        if stmt.tag == "funcdef" then
            if stmt.method ~= nil then
                error("Unsupported function name with method definition at " .. tostring(stmt.line) .. ":" .. tostring(stmt.col))
            end
            if #stmt.parts ~= 1 then
                error("Unsupported function name with " .. tostring(#stmt.parts) .. " parts at " .. tostring(stmt.line) .. ":" .. tostring(stmt.col))
            end
            local dotted = table.concat(stmt.parts, ".")
            local qualified = chunk.package .. "." .. dotted
            stmt.func.cname = alloc_cname("flua_fn_" .. sanitize_c_ident(dotted))
            stmt.func.lua_qualified = qualified
            stmt.func.lua_bare = dotted
            stmt.func.display_name = qualified
            file_funcs[dotted] = stmt.func
            file_funcs[qualified] = stmt.func
        end
    end

    -- 文件级 local function 在整个 chunk 内可见，包括声明之前的前向调用。
    -- 它们不再注册为跨文件可见的裸名，所以前向引用必须在这里绑到本文件函数。
    for i = 1, #chunk.stmts do
        local stmt = chunk.stmts[i]
        if stmt.tag == "localfunc" and chunk_ctx.file_scope[stmt.name] == nil then
            local b = new_binding(stmt.name, "filelocal", chunk_ctx)
            b.funcnode = stmt.func
            chunk_ctx.file_scope[stmt.name] = b
            stmt.pre_binding = b
            if stmt.func.cname == nil then
                stmt.func.cname = alloc_cname("flua_fn_" .. sanitize_c_ident(stmt.name))
            end
            stmt.func.lua_bare = stmt.name
        end
    end

    for i = 1, #chunk.stmts do
        walk_stmt(chunk_ctx, chunk.stmts[i])
    end

    return {
        package = chunk.package,
        all_funcs = all_funcs,
        chunk_ctx = chunk_ctx,
    }
end
