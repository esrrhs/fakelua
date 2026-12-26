-- 纯 Lua C 代码生成器（通用 CVar 路径 + 数学参数特化 + 表结构特化 + AOT 清单）。

package "codegen"

-- 本文件自己的十六进制数字解析。文件级 local function 不再跨文件按名可见。
local function hex_val(b)
    if b >= 48 and b <= 57 then
        return b - 48
    elseif b >= 97 and b <= 102 then
        return b - 87
    elseif b >= 65 and b <= 70 then
        return b - 55
    end
    return -1
end

-- ── 代码生成 ──
-- 输出完整 C 翻译单元：运行时头（原文）+ 全局/声明/实现/绑定/清单。
-- 通用 CVar 路径 + 数学参数特化克隆 + 表结构特化类型。
-- 代码严格按语句顺序发射到临时变量，保证求值顺序与 Lua 一致。

local function emit_func_decls(all_funcs, ir, puts, fn_storage)
puts(fn_storage .. "CVar __fakelua_init(VarClosure *_CL);")
for i = 1, #all_funcs do
    local f = all_funcs[i]
    local params = { "VarClosure *_CL" }
    for j = 1, #f.info.params do
        params[#params + 1] = "CVar " .. f.info.params[j].cname
    end
    if f.vararg then
        params[#params + 1] = "CVar __fakelua_vararg_0"
    end
    puts(fn_storage .. "CVar " .. f.cname .. "(" .. table.concat(params, ", ") .. ");")
    local mi = ir.math_by_cname[f.cname]
    if mi ~= nil then
        local nspecs = 1 << #mi.indices
        for bitmask = 0, nspecs - 1 do
            local plist = {}
            local btypes = mi.binding_types and mi.binding_types[bitmask] or nil
            for j = 1, #mi.param_names do
                local bit = nil
                for k = 1, #mi.indices do
                    if mi.indices[k] == (j - 1) then bit = k - 1; break end
end
                local pb = f.info.params[j]
                local pname = pb.cname
                if bit ~= nil then
                    local kind = type_infer.math_kind(bitmask, bit)
                    local body_t = (btypes ~= nil and btypes[pb]) or kind
                    local cparam = (not pb.boxed and body_t ~= kind) and ("__fl_param_" .. pname) or pname
                    plist[#plist + 1] = type_infer.math_ctype(kind) .. " " .. cparam
                else
                    plist[#plist + 1] = "CVar " .. pname
end
            end
            puts(fn_storage .. type_infer.ret_ctype(mi.ret_types[bitmask]) .. " " .. type_infer.spec_func_name(f.cname, mi.indices, bitmask) .. "(" .. table.concat(plist, ", ") .. ");")
        end
        puts(fn_storage .. "CVar " .. f.cname .. "__dyn(" .. table.concat(params, ", ") .. ");")
    end
end

end

local function emit_func_impls(all_funcs, bodies, spec_bodies, ir, puts, puts_all, spec_entry_lines, spec_exit_lines, display_of, fn_storage)
for i = 1, #all_funcs do
    local f = all_funcs[i]
    local body = bodies[f]
    local params = { "VarClosure *_CL" }
    for j = 1, #f.info.params do
        params[#params + 1] = "CVar " .. f.info.params[j].cname
    end
    if f.vararg then
        params[#params + 1] = "CVar __fakelua_vararg_0"
    end
    local mi = ir.math_by_cname[f.cname]
    if mi ~= nil then
        local nspecs = 1 << #mi.indices
        local dyn_args = { "_CL" }
        for j = 1, #f.info.params do dyn_args[#dyn_args + 1] = f.info.params[j].cname end
        if f.vararg then dyn_args[#dyn_args + 1] = "__fakelua_vararg_0" end
        for bitmask = 0, nspecs - 1 do
            local plist, call_args, widened_decls = {}, { "NULL" }, {}
            local spec_mask, float_mask = 0, 0
            local btypes = mi.binding_types and mi.binding_types[bitmask] or nil
            for j = 1, #mi.param_names do
                local bit = nil
                for k = 1, #mi.indices do
                    if mi.indices[k] == (j - 1) then bit = k - 1; break end
end
                local pb = f.info.params[j]
                local pname = pb.cname
                if bit ~= nil then
                    local kind = type_infer.math_kind(bitmask, bit)
                    local body_t = (btypes ~= nil and btypes[pb]) or kind
                    if not pb.boxed and body_t ~= kind then
                        local in_name = "__fl_param_" .. pname
                        plist[#plist + 1] = type_infer.math_ctype(kind) .. " " .. in_name
                        if body_t == "FLOAT" then
                            widened_decls[#widened_decls + 1] = "    double " .. pname .. " = (double)" .. in_name .. ";"
                        else
                            widened_decls[#widened_decls + 1] = "    CVar " .. pname .. " = " .. type_infer.box_native(in_name, kind) .. ";"
                        end
                    else
                        plist[#plist + 1] = type_infer.math_ctype(kind) .. " " .. pname
                    end
                    call_args[#call_args + 1] = type_infer.box_native(pname, kind)
                    spec_mask = spec_mask | (1 << (j - 1))
                    if kind == "FLOAT" then float_mask = float_mask | (1 << (j - 1)) end
                else
                    plist[#plist + 1] = "CVar " .. pname
                    call_args[#call_args + 1] = pname
end
            end
            local sn = type_infer.spec_func_name(f.cname, mi.indices, bitmask)
            local rtc = type_infer.ret_ctype(mi.ret_types[bitmask])
            local sbody = spec_bodies[f][bitmask]
            puts(fn_storage .. rtc .. " " .. sn .. "(" .. table.concat(plist, ", ") .. ") {")
            puts_all(spec_entry_lines(display_of(f), f.line or 1))
            for j = 1, #widened_decls do puts(widened_decls[j]) end
            for j = 1, #sbody.temps do puts(sbody.temps[j]) end
            puts_all(sbody.lines)
            local def_ret = (rtc == "int64_t") and "0" or ((rtc == "double") and "0.0" or "kNil")
            puts("#if FL_SPEC_TRACK_FRAME")
            puts("{ " .. rtc .. " __fl_frame_ret = " .. def_ret .. "; FL_LUA_POP(&__fl_saved_frame); return __fl_frame_ret; }")
            puts("#else")
            puts("return " .. def_ret .. ";")
            puts("#endif")
            puts_all(spec_exit_lines())
            puts("}")
        end
        puts(fn_storage .. "CVar " .. f.cname .. "__dyn(" .. table.concat(params, ", ") .. ") {")
        puts_all(spec_entry_lines(display_of(f), f.line or 1))
        for j = 1, #body.temps do puts(body.temps[j]) end
        puts_all(body.lines)
        puts("#if FL_SPEC_TRACK_FRAME")
        puts("{ CVar __fl_frame_ret = kNil; FL_LUA_POP(&__fl_saved_frame); return __fl_frame_ret; }")
        puts("#else")
        puts("return kNil;")
        puts("#endif")
        puts_all(spec_exit_lines())
        puts("}")
        puts(fn_storage .. "CVar " .. f.cname .. "(" .. table.concat(params, ", ") .. ") {")
        local checks = {}
        for k = 1, #mi.indices do
            local pname = f.info.params[mi.indices[k] + 1].cname
            checks[#checks + 1] = "(" .. pname .. ".type_ != VAR_INT && " .. pname .. ".type_ != VAR_FLOAT)"
        end
        puts("    if (UNLIKELY(" .. table.concat(checks, " || ") .. ")) { return " .. f.cname .. "__dyn(" .. table.concat(dyn_args, ", ") .. "); }")
        puts("    int flua_spec_idx = 0;")
        for k = 1, #mi.indices do
            local pname = f.info.params[mi.indices[k] + 1].cname
            puts("    flua_spec_idx |= ((" .. pname .. ".type_ == VAR_FLOAT ? 1 : 0) << " .. tostring(k - 1) .. ");")
        end
        puts("    switch (flua_spec_idx) {")
        for bitmask = 0, nspecs - 1 do
            local sn = type_infer.spec_func_name(f.cname, mi.indices, bitmask)
            local rtc = type_infer.ret_ctype(mi.ret_types[bitmask])
            local args = {}
            for j = 1, #f.info.params do
                local bit = nil
                for k = 1, #mi.indices do
                    if mi.indices[k] == (j - 1) then bit = k - 1; break end
end
                local pname = f.info.params[j].cname
                if bit ~= nil then
                    args[#args + 1] = pname .. ((type_infer.math_kind(bitmask, bit) == "FLOAT") and ".data_.f" or ".data_.i")
                else
                    args[#args + 1] = pname
end
            end
            if rtc == "int64_t" or rtc == "double" then
                puts("        case " .. tostring(bitmask) .. ": { " .. rtc .. " flua_r_" .. tostring(bitmask) .. " = " .. sn .. "(" .. table.concat(args, ", ") .. "); return " .. type_infer.box_native("flua_r_" .. tostring(bitmask), mi.ret_types[bitmask]) .. "; }")
            else
                puts("        case " .. tostring(bitmask) .. ": return " .. sn .. "(" .. table.concat(args, ", ") .. ");")
            end
        end
        puts("    }")
        puts("    return kNil;")
        puts("}")
    else
        puts(fn_storage .. "CVar " .. f.cname .. "(" .. table.concat(params, ", ") .. ") {")
        puts_all(spec_entry_lines(display_of(f), f.line or 1))
        for j = 1, #body.temps do puts(body.temps[j]) end
        puts_all(body.lines)
        puts("#if FL_SPEC_TRACK_FRAME")
        puts("{ CVar __fl_frame_ret = kNil; FL_LUA_POP(&__fl_saved_frame); return __fl_frame_ret; }")
        puts("#else")
        puts("return kNil;")
        puts("#endif")
        puts_all(spec_exit_lines())
        puts("}")
    end
end
end

local function emit_fn_map(all_funcs, ir, puts, c_escape, display_of)
-- fn map
puts("#if !FL_SPEC_TRACK_FRAME")
puts("static const FlLuaFnMap fl_lua_fn_map[] = {")
local fn_map_n = 0
for i = 1, #all_funcs do
    local f = all_funcs[i]
    local mi = ir.math_by_cname[f.cname]
    if mi ~= nil then
        puts("    { (const void *)" .. f.cname .. ", " .. c_escape(display_of(f)) .. ", " .. tostring(f.line or 1) .. ", 1 },")
        fn_map_n = fn_map_n + 1
        local nspecs = 1 << #mi.indices
        for bitmask = 0, nspecs - 1 do
            puts("    { (const void *)" .. type_infer.spec_func_name(f.cname, mi.indices, bitmask) .. ", " .. c_escape(display_of(f)) .. ", " .. tostring(f.line or 1) .. ", 0 },")
            fn_map_n = fn_map_n + 1
        end
        puts("    { (const void *)" .. f.cname .. "__dyn, " .. c_escape(display_of(f)) .. ", " .. tostring(f.line or 1) .. ", 0 },")
        fn_map_n = fn_map_n + 1
    else
        puts("    { (const void *)" .. f.cname .. ", " .. c_escape(display_of(f)) .. ", " .. tostring(f.line or 1) .. ", 0 },")
        fn_map_n = fn_map_n + 1
    end
end
puts("    { (const void *)__fakelua_init, \"(main chunk)\", 1, 0 },")
fn_map_n = fn_map_n + 1
puts("};")
puts("static const int fl_lua_fn_map_n = " .. tostring(fn_map_n) .. ";")
puts("#endif")

end



local function emit_file_globals(chunk, ir, puts)
    local file_locals = {}
    local file_local_exps = {}
    local chunk_localfunc_names = {}
    for i = 1, #chunk.stmts do
        local stmt = chunk.stmts[i]
        if stmt.tag == "local" then
            for j = 1, #stmt.bindings do
                local b = stmt.bindings[j]
                file_locals[#file_locals + 1] = b
                file_local_exps[b] = stmt.exps[j]
            end
        elseif stmt.tag == "localfunc" then
            file_locals[#file_locals + 1] = stmt.binding
            chunk_localfunc_names[stmt.func] = stmt.name
        end
    end
    local const_cg = {}
    const_cg.lines = {}
    const_cg.temps = {}
    const_cg.ir = ir
    const_cg.snap = ir.main_eval_types
    const_cg.btypes = ir.main_binding_types
    const_cg.is_dyn = false
    const_cg.emit = function() end
    const_cg.new_temp = function(prefix) return "" end
    const_cg.new_typed_temp = function(prefix, ctype) return "" end
    const_cg.new_typed_temp = function() return "" end
    const_cg.snapshot = function() return { 0, 0 } end
    const_cg.rollback = function() end
    for i = 1, #file_locals do
        local b = file_locals[i]
        local gt = ir.global_const_vars[b]
        if gt == "INT" then
            local e = file_local_exps[b]
            local ne = (e ~= nil) and native_emit.try_compile_native_expr(const_cg, e) or "0"
            puts("static const int64_t " .. b.cname .. " = " .. (ne or "0") .. ";")
        elseif gt == "FLOAT" then
            local e = file_local_exps[b]
            local ne = (e ~= nil) and native_emit.try_compile_native_expr(const_cg, e) or "0.0"
            puts("static const double " .. b.cname .. " = " .. (ne or "0.0") .. ";")
        else
            puts("static CVar " .. b.cname .. ";")
        end
    end
    return file_locals, chunk_localfunc_names
end

function generate(chunk, resolved, runtime_header, source_name, opts, ir)
    if ir == nil then ir = { math_by_cname = {}, table_spec_infos = {}, spec_type_metadata = {} } end
    local package_name = chunk.package
    local all_funcs = resolved.all_funcs
    local chunk_ctx = resolved.chunk_ctx

    local sid_by_string = {}
    local sid_list = {}
    local function intern(s)
        local idx = sid_by_string[s]
        if idx ~= nil then
            return idx
        end
        idx = #sid_list
        sid_by_string[s] = idx
        sid_list[#sid_list + 1] = s
        return idx
    end

    -- 与种子 EscapeCStringLiteral 逐字节一致（\\\\ \\" \\n \\r \\t + 其余控制/高位字节 \\ooo），
    -- 且分段拼装：内嵌运行时分块是 16KB 字符串，整串逐字建表会触发 arena 单块上限。
    local function c_escape(s)
        local parts = {}
        local pos = 1
        while pos <= #s do
            local seg = string.sub(s, pos, pos + 4095)
            local out = {}
            for i = 1, #seg do
                local b = string.byte(seg, i)
                if b == 34 then
                    out[#out + 1] = "\\\""
                elseif b == 92 then
                    out[#out + 1] = "\\\\"
                elseif b == 10 then
                    out[#out + 1] = "\\n"
                elseif b == 13 then
                    out[#out + 1] = "\\r"
                elseif b == 9 then
                    out[#out + 1] = "\\t"
                elseif b >= 32 and b < 127 then
                    out[#out + 1] = string.char(b)
                else
                    out[#out + 1] = string.format("\\%03o", b)
end
            end
            parts[#parts + 1] = table.concat(out)
            pos = pos + 4096
        end
        return "\"" .. table.concat(parts) .. "\""
    end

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

    local function func_params_count_of(f)
        local n = #f.params
        if f.vararg then
            n = n + 1
        end
        return n
    end

    -- 种子静态库常量拦截（c_gen CompileVar kDot）：math.pi/huge/maxinteger/mininteger、
    -- string.charpattern、utf8.charpattern 在编译期折叠为字面量 CVar。
    -- io.stderr.write(...) 这类点号方法调用：io.stderr 是标准流文件对象，
    -- 整条链不是原生函数名，须按"取对象 → 取方法 → 调用"生成（与种子 ResolveCalleeName 只识别两段链一致）。
    local function is_io_std_handle_method(chain)
        if chain == nil then
            return false
        end
        return string.match(chain, "^io%.stdin%.") ~= nil or string.match(chain, "^io%.stdout%.") ~= nil
            or string.match(chain, "^io%.stderr%.") ~= nil
    end

    local function native_const_fragment(chain)
        if chain == "math.pi" then
            return "(CVar){.type_ = VAR_FLOAT, .data_.f = 3.14159265358979323846}"
        elseif chain == "math.huge" then
            return "(CVar){.type_ = VAR_FLOAT, .data_.f = HUGE_VAL}"
        elseif chain == "math.maxinteger" then
            return "(CVar){.type_ = VAR_INT, .data_.i = 9223372036854775807LL}"
        elseif chain == "math.mininteger" then
            return "(CVar){.type_ = VAR_INT, .data_.i = (-9223372036854775807LL - 1LL)}"
        elseif chain == "string.charpattern" then
            local sid = intern(string.char(91, 0, 45, 255, 93))
            return "(CVar){.type_ = VAR_STRINGID, .data_.i = __fakelua_cache_sid_" .. tostring(sid) .. "}"
        elseif chain == "utf8.charpattern" then
            local sid = intern(string.char(91, 0, 45, 127, 194, 45, 244, 93, 91, 128, 45, 191, 93, 42))
            return "(CVar){.type_ = VAR_STRINGID, .data_.i = __fakelua_cache_sid_" .. tostring(sid) .. "}"
        elseif chain == "io.stdin" or chain == "io.stdout" or chain == "io.stderr" then
            -- io 标准流文件对象（Lua 5.4 语义）：运行期调用内部取值函数 io.__std_*
            return "FakeluaCallByName(_S, FAKELUA_JIT_TYPE, \"io.__std_" .. string.sub(chain, 4) .. "\", 0)"
        end
        return nil
    end

    local function number_fragment(text)
        local is_hex = string.sub(text, 1, 1) == "0" and (string.sub(text, 2, 2) == "x" or string.sub(text, 2, 2) == "X")
        local floatish = false
        if is_hex then
            for i = 3, #text do
                local c = string.sub(text, i, i)
                if c == "." or c == "p" or c == "P" then
                    floatish = true
end
            end
        else
            for i = 1, #text do
                local c = string.sub(text, i, i)
                if c == "." or c == "e" or c == "E" then
                    floatish = true
end
            end
        end
        if not floatish then
            local v = 0
            local base = 10
            local i = 1
            if is_hex then
                base = 16
                i = 3
            end
            while i <= #text do
                local d = hex_val(string.byte(text, i))
                if d < 0 then
                    break
end
                v = v * base + d
                i = i + 1
            end
            return "(CVar){.type_ = VAR_INT, .data_.i = (int64_t)(" .. string.format("%d", v) .. ")}"
        end
        local lit = text
        if is_hex then
            local has_p = false
            for i = 3, #text do
                local c = string.sub(text, i, i)
                if c == "p" or c == "P" then
                    has_p = true
end
            end
            if not has_p then
                lit = text .. "p0"
            end
        end
        return "(CVar){.type_ = VAR_FLOAT, .data_.f = (double)(" .. lit .. ")}"
    end

    local function generate_body(funcnode, ctx, is_chunk, spec_ctx)
        local lines = {}
        local temps = {}
        local temp_counter = 0
        local cg = {}
        cg.lines = lines
        cg.temps = temps
        cg.ir = ir
        cg.snap = (spec_ctx ~= nil and spec_ctx.snap ~= nil) and spec_ctx.snap or ((ir ~= nil and not is_chunk and ir.func_snaps ~= nil and ir.func_snaps[funcnode] ~= nil) and ir.func_snaps[funcnode] or ir.main_eval_types)
        cg.btypes = (spec_ctx ~= nil and spec_ctx.btypes ~= nil) and spec_ctx.btypes or ir.main_binding_types
        cg.is_dyn = (spec_ctx ~= nil and spec_ctx.is_dyn == true)
        cg.spec_ctx = spec_ctx
        cg.intern = intern
        cg.c_escape = c_escape
        local cache_counter = 0
        local loop_stack = {}
        local label_stack = {}
        local label_counter = 0

        local function emit(s)
            lines[#lines + 1] = s
        end

        local function loc_set(line_no)
            emit("#line " .. tostring(line_no) .. " " .. c_escape(source_name))
            emit("#if FL_LUA_RECORD_STMT_LINE")
            emit("FL_LOC_SET(fl_lua_file, " .. tostring(line_no) .. ");")
            emit("#endif")
        end

        local function new_typed_temp(prefix, ctype)
            local id = temp_counter
            temp_counter = temp_counter + 1
            local name = prefix .. "_" .. tostring(id)
            temps[#temps + 1] = "    " .. (ctype or "CVar") .. " " .. name .. ";"
            return name
        end
        local function new_temp(prefix)
            return new_typed_temp(prefix, "CVar")
        end

        local function new_cache()
            cache_counter = cache_counter + 1
            local name = "flua_cc_" .. tostring(cache_counter)
            temps[#temps + 1] = "static FlCallCache " .. name .. " = {0, NULL, 0, 0, 0};"
            return name
        end

        local gen_exp
        local gen_single
        local gen_call
        local gen_chain_root
        local gen_stmt, gen_multi_assign, gen_table_array_field
        local gen_block

        local function is_expandable(node)
            return node.tag == "call" or node.tag == "vararg"
        end

        local function ref_fragment(node)
            local ref = node.ref
            if ref == nil then
                error("internal: unresolved identifier " .. tostring(node.name))
            end
            if ref.kind == "local" then
                local b = ref.binding
                if b.boxed then
                    return "FlLoadUpvalueBox(" .. b.boxname .. ")"
                end
                local bt = native_emit.get_binding_type(cg, b)
                if type_infer.is_num(bt) then
                    return type_infer.box_native(b.cname, bt)
                end
                return b.cname
            elseif ref.kind == "upvalue" then
                return "FlLoadUpvalueBox(_CL->upvalues[" .. tostring(ref.index) .. "])"
            elseif ref.kind == "filelocal" then
                local ft = ir.global_const_vars[ref.binding]
                if type_infer.is_num(ft) then
                    return type_infer.box_native(ref.binding.cname, ft)
                end
                return ref.binding.cname
            elseif ref.kind == "filefunc" then
                local f = ref.func
                return "FlMakeClosure(_S, (void *)" .. f.cname .. ", 0, " .. tostring(func_params_count_of(f)) .. ", " .. (f.vararg and "1" or "0") .. ")"
            elseif ref.kind == "version" then
                local ver = nil
                if opts ~= nil then
                    ver = opts.version
end
                if ver == nil then
                    ver = "2.1.0"
end
                local sid = intern("Fakelua " .. ver)
                return "(CVar){.type_ = VAR_STRINGID, .data_.i = __fakelua_cache_sid_" .. tostring(sid) .. "}"
            elseif ref.kind == "native" then
                error("native function '" .. ref.name .. "' cannot be used as a value; fakelua dispatches native calls by name at compile time, call it directly or wrap it in a Lua function at " .. tostring(node.line) .. ":" .. tostring(node.col))
            elseif ref.kind == "nativeroot" then
                error("unknown variable '" .. ref.name .. "'; fakelua has no implicit globals, declare it with 'local' first at " .. tostring(node.line) .. ":" .. tostring(node.col))
            end
            error("internal: bad ref kind " .. tostring(ref.kind))
        end

        local function native_chain_name(node)
            local parts = {}
            local cur = node
            while cur.tag == "field" do
                parts[#parts + 1] = cur.name
                cur = cur.obj
            end
            if cur.tag ~= "ident" or cur.ref == nil or (cur.ref.kind ~= "nativeroot" and cur.ref.kind ~= "dynamic") then
                return nil
            end
            local rev = { cur.name }
            for i = #parts, 1, -1 do
                rev[#rev + 1] = parts[i]
            end
            return table.concat(rev, ".")
        end

        gen_chain_root = function(node)
            local cur = node
            while cur.tag == "field" do
                cur = cur.obj
            end
            return cur
        end

        local function make_closure_fragment(fnode)
            local info = fnode.info
            local parts = { "FlMakeClosure(_S, (void *)" .. fnode.cname .. ", " .. tostring(#info.ctx.upvalues) .. ", " .. tostring(func_params_count_of(fnode)) .. ", " .. (fnode.vararg and "1" or "0") }
            for i = 1, #info.ctx.upvalues do
                local up = info.ctx.upvalues[i]
                if up.from_kind == "local" then
                    parts[#parts + 1] = up.binding.boxname
                else
                    parts[#parts + 1] = "_CL->upvalues[" .. tostring(up.from_index) .. "]"
end
            end
            return table.concat(parts, ", ") .. ")"
        end

        local function eval_args(argnodes)
            local frags = {}
            for i = 1, #argnodes do
                local a = argnodes[i]
                if i == #argnodes and is_expandable(a) then
                    frags[#frags + 1] = gen_exp(a)
                else
                    frags[#frags + 1] = gen_single(a)
end
            end
            return frags
        end

        local string_library_methods = {
            len = true, sub = true, rep = true, reverse = true, lower = true, upper = true, byte = true,
            char = true, format = true, dump = true, find = true, match = true, gmatch = true, gsub = true,
            pack = true, unpack = true, packsize = true,
            compare = true, lt = true, le = true, gt = true, ge = true,
        }

        gen_call = function(node)
            local dspec = native_emit.try_compile_spec_direct_call(cg, node)
            if dspec ~= nil then return dspec end
            local result = new_temp("flua_call_res")
            if node.method == nil and node.func.tag == "ident" and node.func.name == "FAKELUA_SET_TABLE" then
                local tv = gen_single(node.args[1])
                local kv = gen_single(node.args[2])
                local vv = gen_single(node.args[3])
                emit("FlSetTable(" .. tv .. ", " .. kv .. ", " .. vv .. ");")
                emit(result .. " = kNil;")
                return result
            end
            local frags = {}
            local callee_frag = nil
            local named = nil
            local direct_func = nil
            local function append_frags(list)
                for i = 1, #list do
                    frags[#frags + 1] = list[i]
end
            end
            local string_method = false
            if node.method ~= nil then
                local obj = gen_single(node.func)
                frags[#frags + 1] = obj
                append_frags(eval_args(node.args))
                -- 非表值的 colon 方法调用转发（s:match() ≡ string.match(s, ...)），与种子
                -- CGen::TryBuildLibraryMethodCall 对齐；否则 FlGetTableStrId 对 string 报
                -- "attempt to index a non-table value"。
                if string_library_methods[node.method] then
                    string_method = true
                else
                    local ft = new_temp("flua_call")
                    emit(ft .. " = FlGetTableStrId(" .. obj .. ", __fakelua_cache_sid_" .. tostring(intern(node.method)) .. ");")
                    callee_frag = ft
end
            elseif node.func.tag == "ident" and node.func.ref ~= nil and node.func.ref.kind == "filefunc" then
                local last_expand = #node.args > 0 and is_expandable(node.args[#node.args])
                if not last_expand then
                    direct_func = node.func.ref.func
                else
                    callee_frag = ref_fragment(node.func)
end
                append_frags(eval_args(node.args))
            elseif node.func.tag == "ident" and node.func.ref ~= nil and (node.func.ref.kind == "native" or node.func.ref.kind == "dynamic") then
                named = node.func.ref.name
                append_frags(eval_args(node.args))
            elseif (node.func.tag == "field" or node.func.tag == "index") and native_chain_name(gen_chain_root(node.func)) ~= nil
                and not is_io_std_handle_method(native_chain_name(node.func)) then
                named = native_chain_name(node.func)
                append_frags(eval_args(node.args))
            else
                callee_frag = gen_single(node.func)
                append_frags(eval_args(node.args))
            end

            -- 原生调用内联（种子 c_gen CompileMathLibraryCall / string 方法特化同级）：
            -- 数值守卫命中走 libm/运行时内联辅助，未命中回退 FakeluaCallByName（错误语义不变）。
            local function emit_native_inline(iname, iargs, iresult)
                local function mat(frag)
                    if string.match(frag, "^[%a_][%w_]*$") then
                        return frag
                    end
                    local mt = new_temp("flua_nmat")
                    emit(mt .. " = " .. frag .. ";")
                    return mt
end
                local function callbyname(margs)
                    local parts = { iname }
                    if #margs > 0 then
                        parts[#parts + 1] = table.concat(margs, ", ")
                    end
                    emit(iresult .. " = FakeluaCallByName(_S, FAKELUA_JIT_TYPE, " .. c_escape(iname) .. ", " .. tostring(#margs) .. (parts[2] ~= nil and (", " .. parts[2]) or "") .. ");")
end
                local function isnum(x)
                    return "(" .. x .. ".type_ == VAR_INT || " .. x .. ".type_ == VAR_FLOAT)"
end
                local function numof(x)
                    return "(" .. x .. ".type_ == VAR_INT ? (double)(" .. x .. ").data_.i : (" .. x .. ").data_.f)"
end
                local function guarded_unary(cfunc, lua_name)
                    local a = mat(iargs[1])
                    emit("if (LIKELY(" .. isnum(a) .. ")) {")
                    emit("    " .. iresult .. " = (CVar){.type_ = VAR_FLOAT, .data_.f = " .. cfunc .. "(" .. numof(a) .. ")};")
                    emit("} else {")
                    emit("    " .. iresult .. " = FakeluaCallByName(_S, FAKELUA_JIT_TYPE, " .. c_escape(lua_name) .. ", 1, " .. a .. ");")
                    emit("}")
                    return true
end
                if iname == "math.abs" and #iargs == 1 then
                    local a = mat(iargs[1])
                    emit("if (" .. a .. ".type_ == VAR_INT) {")
                    emit("    int64_t __fl_abs = (" .. a .. ").data_.i;")
                    emit("    if (__fl_abs < 0) __fl_abs = (int64_t)(0ull - (uint64_t)__fl_abs);")
                    emit("    " .. iresult .. " = (CVar){.type_ = VAR_INT, .data_.i = __fl_abs};")
                    emit("} else if (" .. a .. ".type_ == VAR_FLOAT) {")
                    emit("    " .. iresult .. " = (CVar){.type_ = VAR_FLOAT, .data_.f = fabs((" .. a .. ").data_.f)};")
                    emit("} else {")
                    callbyname({ a })
                    emit("}")
                    return true
                elseif iname == "math.floor" and #iargs == 1 then
                    local a = mat(iargs[1])
                    emit(iresult .. " = ((" .. isnum(a) .. ") ? FlMathFloor(" .. a .. ") : FakeluaCallByName(_S, FAKELUA_JIT_TYPE, \"math.floor\", 1, " .. a .. "));")
                    return true
                elseif iname == "math.ceil" and #iargs == 1 then
                    local a = mat(iargs[1])
                    emit(iresult .. " = ((" .. isnum(a) .. ") ? FlMathCeil(" .. a .. ") : FakeluaCallByName(_S, FAKELUA_JIT_TYPE, \"math.ceil\", 1, " .. a .. "));")
                    return true
                elseif (iname == "math.max" or iname == "math.min") and #iargs == 2 then
                    local a1 = mat(iargs[1])
                    local a2 = mat(iargs[2])
                    local ct = new_temp("flua_cmp")
                    if iname == "math.max" then
                        emit("OpGe((" .. a1 .. "), (" .. a2 .. "), " .. ct .. ");")
                    else
                        emit("OpLe((" .. a1 .. "), (" .. a2 .. "), " .. ct .. ");")
                    end
                    emit(iresult .. " = (" .. ct .. ".data_.b ? (" .. a1 .. ") : (" .. a2 .. "));")
                    return true
                elseif iname == "math.pow" and #iargs == 2 then
                    local a1 = mat(iargs[1])
                    local a2 = mat(iargs[2])
                    emit("if (LIKELY(" .. isnum(a1) .. " && " .. isnum(a2) .. ")) {")
                    emit("    " .. iresult .. " = (CVar){.type_ = VAR_FLOAT, .data_.f = pow(" .. numof(a1) .. ", " .. numof(a2) .. ")};")
                    emit("} else {")
                    callbyname({ a1, a2 })
                    emit("}")
                    return true
                elseif iname == "math.fmod" and #iargs == 2 then
                    local a1 = mat(iargs[1])
                    local a2 = mat(iargs[2])
                    emit("if (LIKELY(" .. isnum(a1) .. " && " .. isnum(a2) .. ")) {")
                    emit("    " .. iresult .. " = FlMathFmod(" .. a1 .. ", " .. a2 .. ");")
                    emit("} else {")
                    callbyname({ a1, a2 })
                    emit("}")
                    return true
                elseif iname == "math.ldexp" and #iargs == 2 then
                    local a1 = mat(iargs[1])
                    local a2 = mat(iargs[2])
                    temp_counter = temp_counter + 1
                    local et = "flua_ldx_" .. tostring(temp_counter)
                    temps[#temps + 1] = "int64_t " .. et .. ";"
                    emit("if (LIKELY(" .. isnum(a1) .. " && " .. isnum(a2) .. ")) {")
                    emit("    if (" .. a2 .. ".type_ == VAR_INT) { " .. et .. " = (" .. a2 .. ").data_.i; } else { FlToIntChecked((" .. a2 .. ").data_.f, " .. et .. "); }")
                    emit("    " .. iresult .. " = (CVar){.type_ = VAR_FLOAT, .data_.f = FlMathLdexp(" .. numof(a1) .. ", " .. et .. ")};")
                    emit("} else {")
                    callbyname({ a1, a2 })
                    emit("}")
                    return true
                elseif iname == "math.ult" and #iargs == 2 then
                    local a1 = mat(iargs[1])
                    local a2 = mat(iargs[2])
                    emit("if (LIKELY(" .. a1 .. ".type_ == VAR_INT && " .. a2 .. ".type_ == VAR_INT)) {")
                    emit("    " .. iresult .. " = (CVar){.type_ = VAR_BOOL, .data_.b = ((uint64_t)(" .. a1 .. ").data_.i < (uint64_t)(" .. a2 .. ").data_.i)};")
                    emit("} else {")
                    callbyname({ a1, a2 })
                    emit("}")
                    return true
                elseif iname == "math.type" and #iargs == 1 then
                    local a = mat(iargs[1])
                    emit("if (" .. a .. ".type_ == VAR_INT) {")
                    emit("    " .. iresult .. " = (CVar){.type_ = VAR_STRINGID, .data_.i = __fakelua_cache_sid_" .. tostring(intern("integer")) .. "};")
                    emit("} else if (" .. a .. ".type_ == VAR_FLOAT) {")
                    emit("    " .. iresult .. " = (CVar){.type_ = VAR_STRINGID, .data_.i = __fakelua_cache_sid_" .. tostring(intern("float")) .. "};")
                    emit("} else {")
                    emit("    " .. iresult .. " = kNil;")
                    emit("}")
                    return true
                elseif iname == "math.tointeger" and #iargs == 1 then
                    local a = mat(iargs[1])
                    temp_counter = temp_counter + 1
                    local iv = "flua_toi_" .. tostring(temp_counter)
                    temps[#temps + 1] = "int64_t " .. iv .. ";"
                    emit("if (" .. a .. ".type_ == VAR_INT) {")
                    emit("    " .. iresult .. " = " .. a .. ";")
                    emit("} else if (" .. a .. ".type_ == VAR_FLOAT && FlDoubleFitsInt64((" .. a .. ").data_.f, &" .. iv .. ")) {")
                    emit("    " .. iresult .. " = (CVar){.type_ = VAR_INT, .data_.i = " .. iv .. "};")
                    emit("} else {")
                    callbyname({ a })
                    emit("}")
                    return true
                elseif iname == "math.deg" and #iargs == 1 then
                    local a = mat(iargs[1])
                    emit("if (LIKELY(" .. isnum(a) .. ")) {")
                    emit("    " .. iresult .. " = (CVar){.type_ = VAR_FLOAT, .data_.f = " .. numof(a) .. " * (180.0 / 3.14159265358979323846)};")
                    emit("} else {")
                    callbyname({ a })
                    emit("}")
                    return true
                elseif iname == "math.rad" and #iargs == 1 then
                    local a = mat(iargs[1])
                    emit("if (LIKELY(" .. isnum(a) .. ")) {")
                    emit("    " .. iresult .. " = (CVar){.type_ = VAR_FLOAT, .data_.f = " .. numof(a) .. " * (3.14159265358979323846 / 180.0)};")
                    emit("} else {")
                    callbyname({ a })
                    emit("}")
                    return true
                elseif string.sub(iname, 1, 5) == "math." and #iargs == 1 then
                    local fname = string.sub(iname, 6)
                    local unary_libm = {
                        sqrt = true, sin = true, cos = true, tan = true, asin = true, acos = true,
                        atan = true, exp = true, log = true, log10 = true, sinh = true, cosh = true, tanh = true,
                    }
                    if unary_libm[fname] then
                        return guarded_unary(fname, iname)
                    end
                    return false
                elseif iname == "string.char" and #iargs == 1 then
                    local a = mat(iargs[1])
                    emit("if (LIKELY(" .. a .. ".type_ == VAR_INT)) {")
                    emit("    " .. iresult .. " = FlStringChar1((" .. a .. ").data_.i);")
                    emit("} else {")
                    callbyname({ a })
                    emit("}")
                    return true
                elseif (iname == "string.lower" or iname == "string.upper") and #iargs == 1 then
                    local a = mat(iargs[1])
                    local helper = "FlStringLower"
                    if iname == "string.upper" then
                        helper = "FlStringUpper"
                    end
                    emit("if (LIKELY(" .. a .. ".type_ == VAR_STRING || " .. a .. ".type_ == VAR_STRINGID)) {")
                    emit("    " .. iresult .. " = " .. helper .. "(" .. a .. ");")
                    emit("} else {")
                    callbyname({ a })
                    emit("}")
                    return true
                elseif iname == "string.byte" and (#iargs == 1 or #iargs == 2) then
                    local s = mat(iargs[1])
                    if #iargs == 1 then
                        emit("if (LIKELY(" .. s .. ".type_ == VAR_STRING || " .. s .. ".type_ == VAR_STRINGID)) {")
                        emit("    " .. iresult .. " = FlStringByte1(" .. s .. ", 1);")
                        emit("} else {")
                        callbyname({ s })
                        emit("}")
                    else
                        local ix = mat(iargs[2])
                        emit("if (LIKELY((" .. s .. ".type_ == VAR_STRING || " .. s .. ".type_ == VAR_STRINGID) && " .. ix .. ".type_ == VAR_INT)) {")
                        emit("    " .. iresult .. " = FlStringByte1(" .. s .. ", (" .. ix .. ").data_.i);")
                        emit("} else {")
                        callbyname({ s, ix })
                        emit("}")
                    end
                    return true
                elseif iname == "string.rep" and #iargs == 2 then
                    local s = mat(iargs[1])
                    local n = mat(iargs[2])
                    emit("if (LIKELY((" .. s .. ".type_ == VAR_STRING || " .. s .. ".type_ == VAR_STRINGID) && " .. n .. ".type_ == VAR_INT)) {")
                    emit("    " .. iresult .. " = FlStringRep(" .. s .. ", (" .. n .. ").data_.i);")
                    emit("} else {")
                    callbyname({ s, n })
                    emit("}")
                    return true
                elseif iname == "string.reverse" and #iargs == 1 then
                    local a = mat(iargs[1])
                    emit("if (LIKELY(" .. a .. ".type_ == VAR_STRING || " .. a .. ".type_ == VAR_STRINGID)) {")
                    emit("    " .. iresult .. " = FlStringReverse(" .. a .. ");")
                    emit("} else {")
                    callbyname({ a })
                    emit("}")
                    return true
                elseif iname == "string.format" and #iargs == 2 and node.args[1] ~= nil and node.args[1].tag == "string" and parser.decode_string_raw(node.args[1].raw) == "%d" then
                    local a = mat(iargs[2])
                    emit("if (LIKELY(" .. a .. ".type_ == VAR_INT)) {")
                    emit("    " .. iresult .. " = FlFormatInt((" .. a .. ").data_.i);")
                    emit("} else {")
                    emit("    " .. iresult .. " = FakeluaCallByName(_S, FAKELUA_JIT_TYPE, \"string.format\", 2, (CVar){.type_ = VAR_STRINGID, .data_.i = __fakelua_cache_sid_" .. tostring(intern("%d")) .. "}, " .. a .. ");")
                    emit("}")
                    return true
end
                return false
            end

            if direct_func ~= nil then
                local f = direct_func
                local fixed = #f.params
                local call_args = {}
                for i = 1, fixed do
                    local v = frags[i]
                    if v == nil then
                        v = "kNil"
                    end
                    call_args[#call_args + 1] = v
end
                if f.vararg then
                    local extras = #frags - fixed
                    if extras <= 0 then
                        call_args[#call_args + 1] = "kNil"
                    elseif extras == 1 then
                        call_args[#call_args + 1] = frags[fixed + 1]
                    else
                        local mp = { "FlMakeMulti(_S, " .. tostring(extras) }
                        for i = fixed + 1, #frags do
                            mp[#mp + 1] = frags[i]
                        end
                        call_args[#call_args + 1] = table.concat(mp, ", ") .. ")"
                    end
end
                local argstr = "NULL"
                if #call_args > 0 then
                    argstr = "NULL, " .. table.concat(call_args, ", ")
end
                emit(result .. " = " .. f.cname .. "(" .. argstr .. ");")
            elseif named == "table.remove" and node.method == nil and #node.args >= 1 and #node.args <= 2 and not is_expandable(node.args[#node.args]) then
                -- 种子 TryCompileBuiltinTableCall 内联 table.remove（非表实参经 FlLenInt 报 "attempt to get length ..."）
                local has_pos = #node.args >= 2
                temp_counter = temp_counter + 1
                local u = tostring(temp_counter)
                local tt, pc = "flua_rm_t_" .. u, "flua_rm_pc_" .. u
                local ln, ps, ix, it = "flua_tbl_len_" .. u, "flua_tbl_pos_" .. u, "flua_tbl_idx_" .. u, "flua_tbl_item_" .. u
                temps[#temps + 1] = "CVar " .. tt .. ";"
                temps[#temps + 1] = "CVar " .. pc .. ";"
                temps[#temps + 1] = "int64_t " .. ln .. ";"
                temps[#temps + 1] = "int64_t " .. ps .. ";"
                temps[#temps + 1] = "int64_t " .. ix .. ";"
                temps[#temps + 1] = "CVar " .. it .. ";"
                emit(tt .. " = " .. frags[1] .. ";")
                emit(pc .. " = " .. (has_pos and frags[2] or "kNil") .. ";")
                emit("if (LIKELY(" .. pc .. ".type_ == VAR_NIL || " .. pc .. ".type_ == VAR_INT)) {")
                emit("    FlLenInt(" .. tt .. ", " .. ln .. ");")
                emit("    FL_CHECK_CONST_TABLE(" .. tt .. ");")
                emit("    " .. ps .. " = (" .. pc .. ".type_ == VAR_INT) ? " .. pc .. ".data_.i : " .. ln .. ";")
                emit("    if (" .. pc .. ".type_ == VAR_INT && (" .. ps .. " < 1 || " .. ps .. " > " .. ln .. " + 1)) {")
                emit("        FL_RAISE(_S, \"bad argument #2 to 'remove' (position out of bounds)\");")
                emit("    }")
                emit("    if (" .. ps .. " >= 1 && " .. ps .. " <= " .. ln .. ") {")
                emit("        " .. result .. " = FlGetTableInt(" .. tt .. ", " .. ps .. ");")
                emit("        for (" .. ix .. " = " .. ps .. "; " .. ix .. " < " .. ln .. "; " .. ix .. "++) {")
                emit("            " .. it .. " = FlGetTableInt(" .. tt .. ", " .. ix .. " + 1);")
                emit("            FlSetTableInt(" .. tt .. ", " .. ix .. ", " .. it .. ");")
                emit("        }")
                emit("        FlSetTableInt(" .. tt .. ", " .. ln .. ", kNil);")
                emit("    } else {")
                emit("        " .. result .. " = kNil;")
                emit("    }")
                emit("} else {")
                if has_pos then
                    emit("    " .. result .. " = FakeluaCallByName(_S, FAKELUA_JIT_TYPE, \"table.remove\", 2, " .. tt .. ", " .. pc .. ");")
                else
                    emit("    " .. result .. " = FakeluaCallByName(_S, FAKELUA_JIT_TYPE, \"table.remove\", 1, " .. tt .. ");")
                end
                emit("}")
            elseif named == "math.random" and node.method == nil and #node.args <= 2 and (#node.args == 0 or not is_expandable(node.args[#node.args])) then
                -- 种子 TryCompileBuiltinMathCall 内联 math.random（非整数浮点经 FlToIntChecked 报 "number has no integer representation"）
                temp_counter = temp_counter + 1
                local u = tostring(temp_counter)
                if #node.args == 0 then
                    emit(result .. " = (CVar){.type_ = VAR_FLOAT, .data_.f = (double)rand() / ((double)RAND_MAX + 1.0)};")
                elseif #node.args == 1 then
                    local a, v, rv = "flua_rnd_a_" .. u, "flua_val_" .. u, "flua_rv_" .. u
                    temps[#temps + 1] = "CVar " .. a .. ";"
                    temps[#temps + 1] = "int64_t " .. v .. ";"
                    temps[#temps + 1] = "uint64_t " .. rv .. ";"
                    emit(a .. " = " .. frags[1] .. ";")
                    emit("if (" .. a .. ".type_ == VAR_INT || " .. a .. ".type_ == VAR_FLOAT) {")
                    emit("if (" .. a .. ".type_ == VAR_INT) { " .. v .. " = " .. a .. ".data_.i; } else if (" .. a .. ".type_ == VAR_FLOAT) { FlToIntChecked(" .. a .. ".data_.f, " .. v .. "); }")
                    emit("if (" .. v .. " == 0) { " .. rv .. " = (uint64_t)FlRandomInt64(); " .. result .. " = (CVar){.type_ = VAR_INT, .data_.i = (int64_t)" .. rv .. "}; }")
                    emit("else if (" .. v .. " < 0) { FL_RAISE(_S, \"bad argument #1 to 'math.random' (interval is empty)\"); }")
                    emit("else { " .. result .. " = (CVar){.type_ = VAR_INT, .data_.i = 1 + (rand() % " .. v .. ")}; }")
                    emit("} else { " .. result .. " = FakeluaCallByName(_S, FAKELUA_JIT_TYPE, \"math.random\", 1, " .. a .. "); }")
                else
                    local a1, a2, v1, v2 = "flua_rnd_a_" .. u, "flua_rnd_b_" .. u, "flua_val_a_" .. u, "flua_val_b_" .. u
                    local rg, rv = "flua_range_" .. u, "flua_rv_" .. u
                    temps[#temps + 1] = "CVar " .. a1 .. ";"
                    temps[#temps + 1] = "CVar " .. a2 .. ";"
                    temps[#temps + 1] = "int64_t " .. v1 .. ";"
                    temps[#temps + 1] = "int64_t " .. v2 .. ";"
                    temps[#temps + 1] = "uint64_t " .. rg .. ";"
                    temps[#temps + 1] = "uint64_t " .. rv .. ";"
                    emit(a1 .. " = " .. frags[1] .. ";")
                    emit(a2 .. " = " .. frags[2] .. ";")
                    emit("if ((" .. a1 .. ".type_ == VAR_INT || " .. a1 .. ".type_ == VAR_FLOAT) && (" .. a2 .. ".type_ == VAR_INT || " .. a2 .. ".type_ == VAR_FLOAT)) {")
                    emit("if (" .. a1 .. ".type_ == VAR_INT) { " .. v1 .. " = " .. a1 .. ".data_.i; } else if (" .. a1 .. ".type_ == VAR_FLOAT) { FlToIntChecked(" .. a1 .. ".data_.f, " .. v1 .. "); }")
                    emit("if (" .. a2 .. ".type_ == VAR_INT) { " .. v2 .. " = " .. a2 .. ".data_.i; } else if (" .. a2 .. ".type_ == VAR_FLOAT) { FlToIntChecked(" .. a2 .. ".data_.f, " .. v2 .. "); }")
                    emit("if (" .. v1 .. " > " .. v2 .. ") { FL_RAISE(_S, \"bad argument #1 to 'math.random' (interval is empty)\"); }")
                    emit("else if (" .. v1 .. " == " .. v2 .. ") { " .. result .. " = (CVar){.type_ = VAR_INT, .data_.i = " .. v1 .. "}; }")
                    emit("else { " .. rg .. " = (uint64_t)" .. v2 .. " - (uint64_t)" .. v1 .. " + 1; if (" .. rg .. " == 0) { " .. result .. " = (CVar){.type_ = VAR_INT, .data_.i = FlRandomInt64()}; } else { " .. rv .. " = ((uint64_t)rand() << 32) | (uint64_t)rand(); " .. result .. " = (CVar){.type_ = VAR_INT, .data_.i = (int64_t)((uint64_t)" .. v1 .. " + (" .. rv .. " % " .. rg .. "))}; } }")
                    emit("} else { " .. result .. " = FakeluaCallByName(_S, FAKELUA_JIT_TYPE, \"math.random\", 2, " .. a1 .. ", " .. a2 .. "); }")
                end
            elseif named == "select" and node.method == nil and #node.args == 2 and node.args[2].tag == "vararg" then
                -- 仅当第二个实参是字面 ...：空 ... 在变参槽编码为 VAR_NIL，须走 FlSelectHash/FlSelectIndex（种子同）。
                local a0 = node.args[1]
                if a0.tag == "string" and parser.decode_string_raw(a0.raw) == "#" then
                    emit(result .. " = FlSelectHash(" .. frags[2] .. ");")
                else
                    local it = new_temp("flua_sel_i")
                    local vt = new_temp("flua_sel_v")
                    emit(it .. " = " .. frags[1] .. ";")
                    emit(vt .. " = " .. frags[2] .. ";")
                    emit("if (LIKELY(" .. it .. ".type_ == VAR_INT)) {")
                    emit("    " .. result .. " = FlSelectIndex(" .. it .. ".data_.i, " .. vt .. ");")
                    emit("} else {")
                    emit("    " .. result .. " = FakeluaCallByName(_S, FAKELUA_JIT_TYPE, \"select\", 2, " .. it .. ", " .. vt .. ");")
                    emit("}")
end
            elseif named ~= nil and emit_native_inline(named, frags, result) then
                -- 原生内联已发射（含回退分支）
            elseif string_method then
                local k = #frags
                local parts = { "\"string." .. node.method .. "\"", tostring(k) }
                for i = 1, k do parts[#parts + 1] = frags[i] end
                emit(result .. " = FakeluaCallByName(_S, FAKELUA_JIT_TYPE, " .. table.concat(parts, ", ") .. ");")
            elseif named ~= nil then
                local k = #frags
                if k <= 7 then
                    local cache = new_cache()
                    local argstr = ""
                    if k > 0 then
                        argstr = ", " .. table.concat(frags, ", ")
                    end
                    emit(result .. " = FlCallNamed" .. tostring(k) .. "(_S, " .. c_escape(named) .. ", &" .. cache .. argstr .. ");")
                else
                    emit(result .. " = FakeluaCallByName(_S, FAKELUA_JIT_TYPE, " .. c_escape(named) .. ", " .. tostring(k) .. ", " .. table.concat(frags, ", ") .. ");")
end
            else
                local argstr = ""
                if #frags > 0 then
                    argstr = ", " .. table.concat(frags, ", ")
end
                emit(result .. " = FlCallClosure(_S, " .. callee_frag .. ", " .. tostring(#frags) .. argstr .. ");")
            end
            return result
        end

        gen_single = function(node)
            local f = gen_exp(node)
            if node.tag == "call" or node.tag == "vararg" then
                return "FlUnboxMulti(" .. f .. ", 0)"
            end
            return f
        end

        -- 独立函数：gen_exp 寄存器接近上限，表构造里的多值展开逻辑外提。
        gen_table_array_field = function(t, value, posi, is_last)
            if is_last and is_expandable(value) then
                -- 末尾多值展开（种子 FlTableExpandMulti）
                local v = gen_exp(value)
                emit("FlTableExpandMulti(" .. t .. ", " .. tostring(posi) .. ", " .. v .. ");")
            else
                local v = gen_single(value)
                emit("FlSetTableInt(" .. t .. ", " .. tostring(posi) .. ", " .. v .. ");")
            end
        end

        local function gen_table_ctor(node)

            local t = new_temp("flua_tbl")
            local spec_info = ir.table_spec_infos[node]
            if spec_info ~= nil and spec_info.can_specialize and #spec_info.fields > 0 then
                local sn = spec_info.spec_name
                emit("SET_TABLE_SPEC(" .. t .. ", " .. sn .. ", FlGetTableStrId_" .. sn .. ", FlSetTableStrId_" .. sn .. ", " .. tostring(#spec_info.fields) .. ");")
            else
                emit("SET_TABLE(" .. t .. ");")
end
            local posi = 0
            for i = 1, #node.fields do
                local f = node.fields[i]
                if f.fieldname ~= nil then
                    local v = gen_single(f.value)
                    emit("FlSetTableStrId(" .. t .. ", __fakelua_cache_sid_" .. tostring(intern(f.fieldname)) .. ", " .. v .. ");")
                elseif f.key ~= nil then
                    local lk = table_spec.classify_literal_key(f.key)
                    if lk ~= nil and lk.kind == "string" then
                        local sid = intern(lk.key)
                        local v = gen_single(f.value)
                        emit("FlSetTableStrId(" .. t .. ", __fakelua_cache_sid_" .. tostring(sid) .. ", " .. v .. ");")
                    elseif lk ~= nil and lk.kind == "int" then
                        local v = gen_single(f.value)
                        emit("FlSetTableInt(" .. t .. ", " .. native_emit.format_c_int64(lk.int_value) .. ", " .. v .. ");")
                    else
                        local k = gen_single(f.key)
                        local v = gen_single(f.value)
                        emit("FlSetTable(" .. t .. ", " .. k .. ", " .. v .. ");")
                    end
                else
                    posi = posi + 1
                    gen_table_array_field(t, f.value, posi, i == #node.fields)
                end
            end
            native_emit.emit_table_optional_fields(cg, t, spec_info)
            return t
        end

        gen_exp = function(node)
            local tag = node.tag
            if tag == "nil" then
                return "kNil"
            elseif tag == "true" then
                return "kTrue"
            elseif tag == "false" then
                return "kFalse"
            elseif tag == "number" then
                return number_fragment(node.text)
            elseif tag == "string" then
                local sid = intern(parser.decode_string_raw(node.raw))
                return "(CVar){.type_ = VAR_STRINGID, .data_.i = __fakelua_cache_sid_" .. tostring(sid) .. "}"
            elseif tag == "ident" then
                return ref_fragment(node)
            elseif tag == "vararg" then
                if node.ref ~= nil and node.ref.kind == "upvalue" then
                    return "FlLoadUpvalueBox(_CL->upvalues[" .. tostring(node.ref.index) .. "])"
end
                return "__fakelua_vararg_0"
            elseif tag == "paren" then
                return gen_single(node.e)
            elseif tag == "field" then
                local chain = native_chain_name(node)
                if chain ~= nil then
                    local frag = native_const_fragment(chain)
                    if frag ~= nil then
                        return frag
                    end
end
                local obj = gen_single(node.obj)
                local sfr = native_emit.try_spec_field_read(cg, node.obj, obj, node.name)
                if sfr ~= nil then return sfr end
                local t = new_temp("flua_op")
                emit(t .. " = FlGetTableStrId(" .. obj .. ", __fakelua_cache_sid_" .. tostring(intern(node.name)) .. ");")
                return t
            elseif tag == "index" then
                local obj = gen_single(node.obj)
                local sir, lk = native_emit.try_spec_index_read(cg, node.obj, obj, node.key)
                if sir ~= nil then return sir end
                local t = new_temp("flua_op")
                if lk ~= nil then
                    if lk.kind == "int" then
                        emit(t .. " = FlGetTableInt(" .. obj .. ", " .. native_emit.format_c_int64(lk.int_value) .. ");")
                        return t
                    elseif lk.kind == "string" then
                        local sid = intern(lk.key)
                        emit(t .. " = FlGetTableStrId(" .. obj .. ", __fakelua_cache_sid_" .. tostring(sid) .. ");")
                        return t
                    end
                end
                local key = gen_single(node.key)
                emit(t .. " = FlGetTable(" .. obj .. ", " .. key .. ");")
                return t
            elseif tag == "func" then
                return make_closure_fragment(node)
            elseif tag == "call" then
                return gen_call(node)
            elseif tag == "table" then
                return gen_table_ctor(node)
            elseif tag == "binop" then
                if node.op == "and" then
                    local l = gen_single(node.l)
                    local t = new_temp("flua_op")
                    emit(t .. " = " .. l .. ";")
                    emit("if (FlIsTrue(" .. t .. ")) {")
                    local r = gen_single(node.r)
                    emit(t .. " = " .. r .. ";")
                    emit("}")
                    return t
                elseif node.op == "or" then
                    local l = gen_single(node.l)
                    local t = new_temp("flua_op")
                    emit(t .. " = " .. l .. ";")
                    emit("if (!FlIsTrue(" .. t .. ")) {")
                    local r = gen_single(node.r)
                    emit(t .. " = " .. r .. ";")
                    emit("}")
                    return t
end
                local narith = native_emit.compile_native_arith_cvar(cg, node)
                if narith ~= nil then return narith end
                local ncmp = native_emit.compile_native_cmp_cvar(cg, node)
                if ncmp ~= nil then return ncmp end
                local l = gen_single(node.l)
                local r = gen_single(node.r)
                local t = new_temp("flua_op")
                local opmap = {
                    ["+"] = "OpAdd", ["-"] = "OpSub", ["*"] = "OpMul", ["/"] = "OpDiv",
                    ["//"] = "OpFloorDiv", ["%"] = "OpMod", ["^"] = "OpPow",
                    [".."] = "OpConcat", ["=="] = "OpEq", ["~="] = "OpNe",
                    ["<"] = "OpLt", [">"] = "OpGt", ["<="] = "OpLe", [">="] = "OpGe",
                    ["&"] = "OpBitAnd", ["|"] = "OpBitOr", ["~"] = "OpBitXor",
                    ["<<"] = "OpLeftShift", [">>"] = "OpRightShift",
                }
                -- 数值特化快路径（种子 CompileNumericExp/TryCompileNativeExpr 同级）：
                -- 双整走 int64 无符号回绕运算、双数值走 double，未命中回退运行时 Op*（含错误语义）。
                -- 操作数先物化到临时量再重复读，避免字面量片段被多次求值。
                local function materialize(frag)
                    if string.match(frag, "^[%a_][%w_]*$") then
                        return frag
                    end
                    local mt = new_temp("flua_mat")
                    emit(mt .. " = " .. frag .. ";")
                    return mt
end
                local function num_of(x)
                    return "(" .. x .. ".type_ == VAR_INT ? (double)(" .. x .. ").data_.i : (" .. x .. ").data_.f)"
end
                local function both_numeric(x, y)
                    return "((" .. x .. ".type_ == VAR_INT || " .. x .. ".type_ == VAR_FLOAT) && (" .. y .. ".type_ == VAR_INT || " .. y .. ".type_ == VAR_FLOAT))"
end
                local op = node.op
                local handled = true
                if op == "+" or op == "-" or op == "*" then
                    local lm = materialize(l)
                    local rm = materialize(r)
                    emit("if (LIKELY(" .. lm .. ".type_ == VAR_INT && " .. rm .. ".type_ == VAR_INT)) {")
                    emit("    " .. t .. " = (CVar){.type_ = VAR_INT, .data_.i = (int64_t)((uint64_t)(" .. lm .. ").data_.i " .. op .. " (uint64_t)(" .. rm .. ").data_.i)};")
                    emit("} else if (LIKELY(" .. both_numeric(lm, rm) .. ")) {")
                    emit("    " .. t .. " = (CVar){.type_ = VAR_FLOAT, .data_.f = " .. num_of(lm) .. " " .. op .. " " .. num_of(rm) .. "};")
                    emit("} else {")
                    emit("    " .. opmap[op] .. "((" .. lm .. "), (" .. rm .. "), " .. t .. ");")
                    emit("}")
                elseif op == "/" then
                    local lm = materialize(l)
                    local rm = materialize(r)
                    emit("if (LIKELY(" .. both_numeric(lm, rm) .. ")) {")
                    emit("    " .. t .. " = (CVar){.type_ = VAR_FLOAT, .data_.f = " .. num_of(lm) .. " / " .. num_of(rm) .. "};")
                    emit("} else {")
                    emit("    OpDiv((" .. lm .. "), (" .. rm .. "), " .. t .. ");")
                    emit("}")
                elseif op == "//" then
                    local lm = materialize(l)
                    local rm = materialize(r)
                    emit("if (LIKELY(" .. lm .. ".type_ == VAR_INT && " .. rm .. ".type_ == VAR_INT && " .. rm .. ".data_.i != 0)) {")
                    emit("    if (" .. lm .. ".data_.i == INT64_MIN && " .. rm .. ".data_.i == -1) { " .. t .. " = " .. lm .. "; } else {")
                    emit("        int64_t __fl_q = (" .. lm .. ").data_.i / (" .. rm .. ").data_.i;")
                    emit("        int64_t __fl_rem = (" .. lm .. ").data_.i % (" .. rm .. ").data_.i;")
                    emit("        if (__fl_rem != 0 && ((__fl_rem < 0) != ((" .. rm .. ").data_.i < 0))) __fl_q -= 1;")
                    emit("        " .. t .. " = (CVar){.type_ = VAR_INT, .data_.i = __fl_q};")
                    emit("    }")
                    emit("} else {")
                    emit("    OpFloorDiv((" .. lm .. "), (" .. rm .. "), " .. t .. ");")
                    emit("}")
                elseif op == "%" then
                    local lm = materialize(l)
                    local rm = materialize(r)
                    emit("if (LIKELY(" .. lm .. ".type_ == VAR_INT && " .. rm .. ".type_ == VAR_INT && " .. rm .. ".data_.i != 0)) {")
                    emit("    if (" .. lm .. ".data_.i == INT64_MIN && " .. rm .. ".data_.i == -1) {")
                    emit("        " .. t .. " = (CVar){.type_ = VAR_INT, .data_.i = 0};")
                    emit("    } else {")
                    emit("        int64_t __fl_m = (" .. lm .. ").data_.i % (" .. rm .. ").data_.i;")
                    emit("        if (__fl_m != 0 && ((__fl_m < 0) != ((" .. rm .. ").data_.i < 0))) __fl_m += (" .. rm .. ").data_.i;")
                    emit("        " .. t .. " = (CVar){.type_ = VAR_INT, .data_.i = __fl_m};")
                    emit("    }")
                    emit("} else if (LIKELY(" .. both_numeric(lm, rm) .. ")) {")
                    emit("    double __fl_a = " .. num_of(lm) .. ";")
                    emit("    double __fl_b = " .. num_of(rm) .. ";")
                    emit("    double __fl_m = fmod(__fl_a, __fl_b);")
                    emit("    if (__fl_m != 0 && ((__fl_m < 0) != (__fl_b < 0))) __fl_m += __fl_b;")
                    emit("    " .. t .. " = (CVar){.type_ = VAR_FLOAT, .data_.f = __fl_m};")
                    emit("} else {")
                    emit("    OpMod((" .. lm .. "), (" .. rm .. "), " .. t .. ");")
                    emit("}")
                elseif op == "^" then
                    local lm = materialize(l)
                    local rm = materialize(r)
                    emit("if (LIKELY(" .. both_numeric(lm, rm) .. ")) {")
                    emit("    " .. t .. " = (CVar){.type_ = VAR_FLOAT, .data_.f = pow(" .. num_of(lm) .. ", " .. num_of(rm) .. ")};")
                    emit("} else {")
                    emit("    OpPow((" .. lm .. "), (" .. rm .. "), " .. t .. ");")
                    emit("}")
                elseif op == "<" or op == "<=" or op == ">" or op == ">=" then
                    local lm = materialize(l)
                    local rm = materialize(r)
                    emit("if (LIKELY(" .. lm .. ".type_ == VAR_INT && " .. rm .. ".type_ == VAR_INT)) {")
                    emit("    " .. t .. " = (CVar){.type_ = VAR_BOOL, .data_.b = (" .. lm .. ").data_.i " .. op .. " (" .. rm .. ").data_.i};")
                    emit("} else if (LIKELY(" .. lm .. ".type_ == VAR_FLOAT && " .. rm .. ".type_ == VAR_FLOAT)) {")
                    emit("    " .. t .. " = (CVar){.type_ = VAR_BOOL, .data_.b = (" .. lm .. ").data_.f " .. op .. " (" .. rm .. ").data_.f};")
                    emit("} else {")
                    emit("    " .. opmap[op] .. "((" .. lm .. "), (" .. rm .. "), " .. t .. ");")
                    emit("}")
                elseif op == "&" or op == "|" or op == "~" then
                    local lm = materialize(l)
                    local rm = materialize(r)
                    local cop = op
                    if cop == "~" then
                        cop = "^"
                    end
                    emit("if (LIKELY(" .. lm .. ".type_ == VAR_INT && " .. rm .. ".type_ == VAR_INT)) {")
                    emit("    " .. t .. " = (CVar){.type_ = VAR_INT, .data_.i = (" .. lm .. ").data_.i " .. cop .. " (" .. rm .. ").data_.i};")
                    emit("} else {")
                    emit("    " .. opmap[op] .. "((" .. lm .. "), (" .. rm .. "), " .. t .. ");")
                    emit("}")
                elseif op == "<<" or op == ">>" then
                    local lm = materialize(l)
                    local rm = materialize(r)
                    emit("if (LIKELY(" .. lm .. ".type_ == VAR_INT && " .. rm .. ".type_ == VAR_INT && (" .. rm .. ").data_.i >= 0 && (" .. rm .. ").data_.i < 64)) {")
                    if op == "<<" then
                        emit("    " .. t .. " = (CVar){.type_ = VAR_INT, .data_.i = (int64_t)((uint64_t)(" .. lm .. ").data_.i << (uint64_t)(" .. rm .. ").data_.i)};")
                    else
                        emit("    " .. t .. " = (CVar){.type_ = VAR_INT, .data_.i = (int64_t)((uint64_t)(" .. lm .. ").data_.i >> (uint64_t)(" .. rm .. ").data_.i)};")
                    end
                    emit("} else {")
                    emit("    " .. opmap[op] .. "((" .. lm .. "), (" .. rm .. "), " .. t .. ");")
                    emit("}")
                else
                    handled = false
end
                if not handled then
                    -- 操作数必须加括号：字面量 (CVar){...} 里的逗号会拆固定参数宏的实参表
                    emit(opmap[node.op] .. "((" .. l .. "), (" .. r .. "), " .. t .. ");")
end
                return t
            elseif tag == "unop" then
                local nun = native_emit.compile_native_unop_cvar(cg, node)
                if nun ~= nil then return nun end
                local e = gen_single(node.e)
                local t = new_temp("flua_op")
                local function materialize1(frag)
                    if string.match(frag, "^[%a_][%w_]*$") then
                        return frag
                    end
                    local mt = new_temp("flua_mat")
                    emit(mt .. " = " .. frag .. ";")
                    return mt
end
                if node.op == "not" then
                    emit("OpNot((" .. e .. "), " .. t .. ");")
                elseif node.op == "-" then
                    local em = materialize1(e)
                    emit("if (LIKELY(" .. em .. ".type_ == VAR_INT)) {")
                    emit("    " .. t .. " = (CVar){.type_ = VAR_INT, .data_.i = (int64_t)(0ull - (uint64_t)(" .. em .. ").data_.i)};")
                    emit("} else if (LIKELY(" .. em .. ".type_ == VAR_FLOAT)) {")
                    emit("    " .. t .. " = (CVar){.type_ = VAR_FLOAT, .data_.f = -(" .. em .. ").data_.f};")
                    emit("} else {")
                    emit("    OpUnaryMinus((" .. em .. "), " .. t .. ");")
                    emit("}")
                elseif node.op == "#" then
                    emit("OpLen((" .. e .. "), " .. t .. ");")
                elseif node.op == "~" then
                    local em = materialize1(e)
                    emit("if (LIKELY(" .. em .. ".type_ == VAR_INT)) {")
                    emit("    " .. t .. " = (CVar){.type_ = VAR_INT, .data_.i = ~(" .. em .. ").data_.i};")
                    emit("} else {")
                    emit("    OpBitNot((" .. em .. "), " .. t .. ");")
                    emit("}")
end
                return t
            end
            error("unsupported expression in codegen: " .. tostring(tag))
        end
        local function eval_values(exps, want)
            local vals = {}
            local multi = nil
            local multi_idx = 0
            for i = 1, want do
                if multi ~= nil then
                    vals[#vals + 1] = "FlUnboxMulti(" .. multi .. ", " .. tostring(multi_idx) .. ")"
                    multi_idx = multi_idx + 1
                elseif i <= #exps then
                    local e = exps[i]
                    if i == #exps and is_expandable(e) then
                        multi = gen_exp(e)
                        vals[#vals + 1] = "FlUnboxMulti(" .. multi .. ", " .. tostring(multi_idx) .. ")"
                        multi_idx = multi_idx + 1
                    else
                        vals[#vals + 1] = gen_single(e)
                    end
                else
                    vals[#vals + 1] = "kNil"
end
            end
            return vals
        end

        local function store_ident(node, value_frag)
            local ref = node.ref
            if ref.kind == "local" then
                local b = ref.binding
                local bt = native_emit.get_binding_type(cg, b)
                if not b.boxed and type_infer.is_num(bt) then
                    native_emit.emit_typed_assign(cg, b, bt, nil, value_frag)
                    return
                end
                if b.boxed then
                    emit("FlStoreUpvalueBox(_S, " .. b.boxname .. ", " .. value_frag .. ");")
                else
                    emit(b.cname .. " = " .. value_frag .. ";")
end
            elseif ref.kind == "upvalue" then
                emit("FlStoreUpvalueBox(_S, _CL->upvalues[" .. tostring(ref.index) .. "], " .. value_frag .. ");")
            elseif ref.kind == "filelocal" then
                emit(ref.binding.cname .. " = " .. value_frag .. ";")
            else
                error("internal: cannot assign to ref kind " .. tostring(ref.kind))
            end
        end

        local function store_target(target, value_frag)
            if target.tag == "ident" then
                store_ident(target, value_frag)
            elseif target.tag == "field" then
                local obj = gen_single(target.obj)
                local sp = native_emit.lookup_var_spec(cg, target.obj)
                if sp ~= nil and native_emit.emit_table_spec_write(cg, sp, obj, "S_" .. target.name, { kind = "string", key = target.name }, value_frag) then
                    return
                end
                emit("FlSetTableStrId(" .. obj .. ", __fakelua_cache_sid_" .. tostring(intern(target.name)) .. ", " .. value_frag .. ");")
            elseif target.tag == "index" then
                local obj = gen_single(target.obj)
                local sp = native_emit.lookup_var_spec(cg, target.obj)
                local lk = table_spec.classify_literal_key(target.key)
                if sp ~= nil and lk ~= nil and native_emit.emit_table_spec_write(cg, sp, obj, lk.desc, lk, value_frag) then
                    return
                end
                if lk ~= nil then
                    if lk.kind == "int" then
                        emit("FlSetTableInt(" .. obj .. ", " .. native_emit.format_c_int64(lk.int_value) .. ", " .. value_frag .. ");")
                        return
                    elseif lk.kind == "string" then
                        local sid = intern(lk.key)
                        emit("FlSetTableStrId(" .. obj .. ", __fakelua_cache_sid_" .. tostring(sid) .. ", " .. value_frag .. ");")
                        return
                    end
                end
                local key = gen_single(target.key)
                emit("FlSetTable(" .. obj .. ", " .. key .. ", " .. value_frag .. ");")
            else
                error("internal: bad assignment target " .. tostring(target.tag))
            end
        end

        local function emit_return(value_frag, ctype)
            local ct = ctype or "CVar"
            emit("#if FL_SPEC_TRACK_FRAME")
            emit("{ " .. ct .. " __fl_frame_ret = " .. value_frag .. "; FL_LUA_POP(&__fl_saved_frame); return __fl_frame_ret; }")
            emit("#else")
            emit("return " .. value_frag .. ";")
            emit("#endif")
        end

        gen_multi_assign = function(stmt)
                -- Lua 多赋值：先求值全部 LHS 表基址/键，再求值全部 RHS 存入临时量，最后按序写入
                -- （与种子 PreprocessSplitAssign 对齐）。
local lhs = {}
for i = 1, #stmt.targets do
                    local tg = stmt.targets[i]
                    local info = { target = tg }
                    if tg.tag == "field" then
                        info.obj = new_temp("flua_lhs_base")
                        emit(info.obj .. " = " .. gen_single(tg.obj) .. ";")
                    elseif tg.tag == "index" then
                        info.obj = new_temp("flua_lhs_base")
                        emit(info.obj .. " = " .. gen_single(tg.obj) .. ";")
                        info.key = new_temp("flua_lhs_key")
                        emit(info.key .. " = " .. gen_single(tg.key) .. ";")
                    end
                    lhs[i] = info
end
local vals = eval_values(stmt.exps, #stmt.targets)
local tmps = {}
for i = 1, #stmt.targets do
                    tmps[i] = new_temp("flua_assign_tmp")
                    emit(tmps[i] .. " = " .. vals[i] .. ";")
end
for i = 1, #stmt.targets do
                    local info = lhs[i]
                    local tg = info.target
                    if tg.tag == "ident" then
                        store_ident(tg, tmps[i])
                    elseif tg.tag == "field" then
                        emit("FlSetTableStrId(" .. info.obj .. ", __fakelua_cache_sid_" .. tostring(intern(tg.name)) .. ", " .. tmps[i] .. ");")
                    elseif tg.tag == "index" then
                        emit("FlSetTable(" .. info.obj .. ", " .. info.key .. ", " .. tmps[i] .. ");")
                    else
                        error("internal: bad assignment target " .. tostring(tg.tag))
                    end
end
        end

        local function gen_stmt_fornum(stmt)

            if native_emit.try_emit_typed_fornum(cg, stmt) then
                -- emitted typed numeric for loop
            else
            local ctrl = new_temp("flua_for_ctrl")
            local endv = new_temp("flua_for_end")
            local stepv = new_temp("flua_for_step")
            emit(ctrl .. " = " .. gen_single(stmt.init) .. ";")
            emit(endv .. " = " .. gen_single(stmt.limit) .. ";")
            if stmt.step ~= nil then
                emit(stepv .. " = " .. gen_single(stmt.step) .. ";")
            else
                emit(stepv .. " = (CVar){.type_ = VAR_INT, .data_.i = 1};")
end
            emit("if (LIKELY(" .. stepv .. ".type_ == VAR_INT)) { if (UNLIKELY(" .. stepv .. ".data_.i == 0)) { FL_RAISE(_S, \"'for' step is zero\"); } } else if (" .. stepv .. ".type_ == VAR_FLOAT) { if (UNLIKELY(" .. stepv .. ".data_.f == 0.0)) { FL_RAISE(_S, \"'for' step is zero\"); } } else { FL_RAISE(_S, \"'for' step must be a number\"); }")
            local b = stmt.binding
            temp_counter = temp_counter + 1
            local uniq = tostring(temp_counter)
            local cont_label = "flua_for_cont_" .. uniq
            -- Lua 5.4 FORPREP：init 与 step 都是整数时走整数 forlimit（浮点 limit 经 FlForLimitToInt
            -- 裁剪；NaN / 超范围按 step 方向决定跳过），与种子 CompileDynamicForLoop 对齐。
            emit("if (" .. ctrl .. ".type_ == VAR_INT && " .. stepv .. ".type_ == VAR_INT) {")
            emit("int64_t flua_for_icttrl_" .. uniq .. " = " .. ctrl .. ".data_.i;")
            emit("int64_t flua_for_ilim_" .. uniq .. " = 0;")
            emit("int flua_for_skip_" .. uniq .. " = 0;")
            emit("if (" .. endv .. ".type_ == VAR_INT) {")
            emit("    flua_for_ilim_" .. uniq .. " = " .. endv .. ".data_.i;")
            emit("} else if (" .. endv .. ".type_ == VAR_FLOAT) {")
            emit("    flua_for_skip_" .. uniq .. " = FlForLimitToInt(" .. endv .. ".data_.f, " .. stepv .. ".data_.i, &flua_for_ilim_" .. uniq .. ");")
            emit("} else { FL_RAISE(_S, \"'for' limit must be a number\"); }")
            emit("if (!flua_for_skip_" .. uniq .. ") {")
            emit("flua_for_skip_" .. uniq .. " = (" .. stepv .. ".data_.i > 0) ? (flua_for_icttrl_" .. uniq .. " > flua_for_ilim_" .. uniq .. ") : (flua_for_icttrl_" .. uniq .. " < flua_for_ilim_" .. uniq .. ");")
            emit("}")
            emit("while (!flua_for_skip_" .. uniq .. ") {")
            if b.boxed then
                emit("CVar * " .. b.boxname .. " = FlAllocUpvalueBox(_S, FL_IN_CONST_INIT);")
                emit("FlStoreUpvalueBox(_S, " .. b.boxname .. ", (CVar){.type_ = VAR_INT, .data_.i = flua_for_icttrl_" .. uniq .. "});")
            else
                emit("CVar " .. b.cname .. " = (CVar){.type_ = VAR_INT, .data_.i = flua_for_icttrl_" .. uniq .. "};")
end
            loop_stack[#loop_stack + 1] = { cont = cont_label }
            gen_block(stmt.block)
            loop_stack[#loop_stack] = nil
            emit(cont_label .. ":")
            emit("if (!FlForIntAdvance(&flua_for_icttrl_" .. uniq .. ", " .. stepv .. ".data_.i)) break;")
            emit("if ((" .. stepv .. ".data_.i > 0 && flua_for_icttrl_" .. uniq .. " > flua_for_ilim_" .. uniq .. ") || (" .. stepv .. ".data_.i < 0 && flua_for_icttrl_" .. uniq .. " < flua_for_ilim_" .. uniq .. ")) break;")
            emit("}")
            emit("} else {")
            emit("if (" .. ctrl .. ".type_ != VAR_INT && " .. ctrl .. ".type_ != VAR_FLOAT) { FL_RAISE(_S, \"'for' initial value must be a number\"); }")
            emit("if (" .. endv .. ".type_ != VAR_INT && " .. endv .. ".type_ != VAR_FLOAT) { FL_RAISE(_S, \"'for' limit must be a number\"); }")
            emit("double flua_for_fctrl_" .. uniq .. " = CVAR_TO_DOUBLE(" .. ctrl .. ");")
            emit("double flua_for_fend_" .. uniq .. " = CVAR_TO_DOUBLE(" .. endv .. ");")
            emit("double flua_for_fstep_" .. uniq .. " = CVAR_TO_DOUBLE(" .. stepv .. ");")
            -- 浮点 FORPREP 用严格 <（NaN limit 不跳过，循环体执行一次），FORLOOP 步进后用 <=。
            emit("int flua_for_started_" .. uniq .. " = 0;")
            emit("while (1) {")
            emit("if (!flua_for_started_" .. uniq .. ") {")
            emit("    flua_for_started_" .. uniq .. " = 1;")
            emit("    if ((flua_for_fstep_" .. uniq .. " > 0 && (flua_for_fend_" .. uniq .. " < flua_for_fctrl_" .. uniq .. ")) || (flua_for_fstep_" .. uniq .. " < 0 && (flua_for_fctrl_" .. uniq .. " < flua_for_fend_" .. uniq .. "))) break;")
            emit("} else {")
            emit("    flua_for_fctrl_" .. uniq .. " += flua_for_fstep_" .. uniq .. ";")
            emit("    if ((flua_for_fstep_" .. uniq .. " > 0 && !(flua_for_fctrl_" .. uniq .. " <= flua_for_fend_" .. uniq .. ")) || (flua_for_fstep_" .. uniq .. " < 0 && !(flua_for_fend_" .. uniq .. " <= flua_for_fctrl_" .. uniq .. "))) break;")
            emit("}")
            if b.boxed then
                emit("CVar * " .. b.boxname .. " = FlAllocUpvalueBox(_S, FL_IN_CONST_INIT);")
                emit("FlStoreUpvalueBox(_S, " .. b.boxname .. ", (CVar){.type_ = VAR_FLOAT, .data_.f = flua_for_fctrl_" .. uniq .. "});")
            else
                emit("CVar " .. b.cname .. " = (CVar){.type_ = VAR_FLOAT, .data_.f = flua_for_fctrl_" .. uniq .. "};")
end
            loop_stack[#loop_stack + 1] = { cont = cont_label .. "f" }
            gen_block(stmt.block)
            loop_stack[#loop_stack] = nil
            emit(cont_label .. "f: ;")
            emit("}")
            emit("}")
            end
        end

        gen_stmt = function(stmt)
            loc_set(stmt.line or 1)
            local tag = stmt.tag
            if tag == "local" then
                native_emit.emit_local_stmt(cg, stmt, is_chunk)
            elseif tag == "localfunc" then
                local b = stmt.binding
                local cfrag = make_closure_fragment(stmt.func)
                if is_chunk then
                    emit(b.cname .. " = " .. cfrag .. ";")
                elseif b.boxed then
                    emit("CVar * " .. b.boxname .. " = FlAllocUpvalueBox(_S, FL_IN_CONST_INIT);")
                    emit("FlStoreUpvalueBox(_S, " .. b.boxname .. ", " .. cfrag .. ");")
                else
                    emit("CVar " .. b.cname .. " = " .. cfrag .. ";")
end
            elseif tag == "funcdef" then
                if not is_chunk then
                    local cfrag = make_closure_fragment(stmt.func)
                    if stmt.tparts ~= nil and #stmt.tparts == 1 then
                        store_ident(stmt.target_ref, cfrag)
                    else
                        local obj = gen_single(stmt.target_obj)
                        emit("FlSetTableStrId(" .. obj .. ", __fakelua_cache_sid_" .. tostring(intern(stmt.target_last.name)) .. ", " .. cfrag .. ");")
                    end
end
            elseif tag == "assign" then
                if #stmt.targets == 1 then
                    local tg = stmt.targets[1]
                    if tg.tag == "ident" and tg.ref ~= nil and tg.ref.kind == "local" and not tg.ref.binding.boxed then
                        local bt = native_emit.get_binding_type(cg, tg.ref.binding)
                        if type_infer.is_num(bt) and #stmt.exps >= 1 then
                            native_emit.emit_typed_assign(cg, tg.ref.binding, bt, stmt.exps[1], nil)
                        else
                            local vals = eval_values(stmt.exps, 1)
                            store_target(tg, vals[1])
                        end
                    else
                        local vals = eval_values(stmt.exps, 1)
                        store_target(tg, vals[1])
                    end
                else
                    gen_multi_assign(stmt)
                end
                for i = #stmt.targets + 1, #stmt.exps do
                    gen_exp(stmt.exps[i])
end
            elseif tag == "callstmt" then
                gen_exp(stmt.call)
            elseif tag == "do" then
                emit("{")
                gen_block(stmt.block)
                emit("}")
            elseif tag == "if" then
                -- 条件必须在所在分支块内求值（短路）：gen_single 会往 lines 里发射求值语句，
                -- 若在 emit("} else if") 之前调用，语句会落进上一个分支体内。嵌套 else 结构发射。
                local function gen_if_from(idx)
                    local clause = stmt.clauses[idx]
                    local cbool = native_emit.compile_cond_bool(cg, clause.cond)
                    emit("if (" .. cbool .. ") {")
                    gen_block(clause.block)
                    if idx < #stmt.clauses or stmt.else_block ~= nil then
                        emit("} else {")
                        if idx < #stmt.clauses then
                            gen_if_from(idx + 1)
                        else
                            gen_block(stmt.else_block)
                        end
                        emit("}")
                    else
                        emit("}")
                    end
end
                gen_if_from(1)
            elseif tag == "while" then
                local nb = native_emit.try_native_bool(cg, stmt.cond, true)
                if nb ~= nil then
                    emit("while (" .. nb .. ") {")
                    loop_stack[#loop_stack + 1] = { cont = nil }
                    gen_block(stmt.block)
                    loop_stack[#loop_stack] = nil
                    emit("}")
                else
                    emit("while (1) {")
                    local cbool = native_emit.compile_cond_bool(cg, stmt.cond)
                    emit("if (!(" .. cbool .. ")) break;")
                    loop_stack[#loop_stack + 1] = { cont = nil }
                    gen_block(stmt.block)
                    loop_stack[#loop_stack] = nil
                    emit("}")
                end
            elseif tag == "repeat" then
                emit("do {")
                temp_counter = temp_counter + 1
                -- repeat 的 until 条件在循环体之后求值；C 的 continue 会跳过条件求值直接判断上一次的旧值，
                -- 因此 continue 跳到条件之前的标签（与种子 goto until 标签一致）。
                local cont_label = "flua_repeat_cont_" .. tostring(temp_counter)
                loop_stack[#loop_stack + 1] = { cont = cont_label }
                -- until 条件可见 repeat 块内声明的 local：条件放在块的 C 作用域内求值。
                gen_block(stmt.block, function()
                    emit(cont_label .. ": ;")
                    local cbool = native_emit.compile_cond_bool(cg, stmt.cond)
                    emit("if (" .. cbool .. ") break;")
end)
                loop_stack[#loop_stack] = nil
                emit("} while (1);")
            elseif tag == "fornum" then
                gen_stmt_fornum(stmt)
            elseif tag == "forin" then
                -- pairs(t) 单参数形态走表展开特化（与 CGen 一致），其余走迭代器协议
                local is_pairs_spec = false
                local pairs_obj = nil
                if #stmt.exps == 1 and stmt.exps[1].tag == "call" and stmt.exps[1].method == nil and
                    stmt.exps[1].func.tag == "ident" and stmt.exps[1].func.ref ~= nil and
                    stmt.exps[1].func.ref.kind == "native" and stmt.exps[1].func.ref.name == "pairs" and
                    #stmt.exps[1].args == 1 then
                    is_pairs_spec = true
                    pairs_obj = stmt.exps[1].args[1]
end
                if is_pairs_spec then
                    temp_counter = temp_counter + 1
                    local uniq = tostring(temp_counter)
                    local tbl = new_temp("flua_fi_tbl")
                    local sz = "flua_fi_sz_" .. uniq
                    local idx = "flua_fi_idx_" .. uniq
                    local kv = new_temp("flua_fi_k")
                    local vv = new_temp("flua_fi_v")
                    temps[#temps + 1] = "uint32_t " .. sz .. ";"
                    temps[#temps + 1] = "uint32_t " .. idx .. ";"
                    emit(tbl .. " = " .. gen_single(pairs_obj) .. ";")
                    emit("if (UNLIKELY(" .. tbl .. ".type_ != VAR_TABLE)) { FL_RAISE(_S, \"for in: not a table\"); }")
                    emit("FlEnsureNativeSpecSnapshotInline(" .. tbl .. ".data_.t);")
                    emit(sz .. " = " .. tbl .. ".data_.t->count_ + " .. tbl .. ".data_.t->spec_count + " .. tbl .. ".data_.t->arr_size_;")
                    emit("for (" .. idx .. " = 0; " .. idx .. " < " .. sz .. "; " .. idx .. "++) {")
                    emit("GET_TABLE_ENTRY(" .. tbl .. ", " .. idx .. ", " .. kv .. ", " .. vv .. ");")
                    emit("if (" .. vv .. ".type_ == VAR_NIL) { continue; }")
                    for vi = 1, #stmt.names do
                        local b = stmt.bindings[vi]
                        local srcv = kv
                        if vi == 2 then
                            srcv = vv
                        elseif vi > 2 then
                            srcv = "kNil"
                        end
                        if b.boxed then
                            emit("CVar * " .. b.boxname .. " = FlAllocUpvalueBox(_S, FL_IN_CONST_INIT);")
                            emit("FlStoreUpvalueBox(_S, " .. b.boxname .. ", " .. srcv .. ");")
                        else
                            emit("CVar " .. b.cname .. " = " .. srcv .. ";")
                        end
                    end
                    loop_stack[#loop_stack + 1] = { cont = nil }
                    gen_block(stmt.block)
                    loop_stack[#loop_stack] = nil
                    emit("}")
                else
                    if #stmt.exps == 1 and stmt.exps[1].tag == "ident" and stmt.exps[1].ref ~= nil and
                        (stmt.exps[1].ref.kind == "native" or stmt.exps[1].ref.kind == "nativeroot") then
                        error("unsupported in codegen: generic for over native iterator at " .. tostring(stmt.line) .. ":" .. tostring(stmt.col))
                    end
                    local vals = eval_values(stmt.exps, 3)
                    for ei = 4, #stmt.exps do
                        emit("(void)(" .. gen_single(stmt.exps[ei]) .. ");")
                    end
                    local iter_t = new_temp("flua_for_iter")
                    local state_t = new_temp("flua_for_state")
                    local ctrl_t = new_temp("flua_for_ctrl")
                    local res_t = new_temp("flua_for_res")
                    emit(iter_t .. " = " .. vals[1] .. ";")
                    emit(state_t .. " = " .. vals[2] .. ";")
                    emit(ctrl_t .. " = " .. vals[3] .. ";")
                    emit("while (1) {")
                    emit(res_t .. " = FlCallClosure(_S, " .. iter_t .. ", 2, " .. state_t .. ", " .. ctrl_t .. ");")
                    emit(ctrl_t .. " = FlUnboxMulti(" .. res_t .. ", 0);")
                    emit("if (" .. ctrl_t .. ".type_ == VAR_NIL) break;")
                    for vi = 1, #stmt.names do
                        local b = stmt.bindings[vi]
                        -- 与种子一致：第 vi 个循环变量取迭代结果的第 vi-1 个返回值（第 0 个同时是控制变量）
                        local srcv = "FlUnboxMulti(" .. res_t .. ", " .. tostring(vi - 1) .. ")"
                        if b.boxed then
                            emit("CVar * " .. b.boxname .. " = FlAllocUpvalueBox(_S, FL_IN_CONST_INIT);")
                            emit("FlStoreUpvalueBox(_S, " .. b.boxname .. ", " .. srcv .. ");")
                        else
                            emit("CVar " .. b.cname .. " = " .. srcv .. ";")
                        end
                    end
                    loop_stack[#loop_stack + 1] = { cont = nil }
                    gen_block(stmt.block)
                    loop_stack[#loop_stack] = nil
                    emit("}")
end
            elseif tag == "return" then
                if #stmt.exps == 0 then
                    local rc = (spec_ctx ~= nil and type_infer.is_num(spec_ctx.ret_type)) and type_infer.ret_ctype(spec_ctx.ret_type) or "CVar"
                    local dv = (rc == "int64_t") and "0" or ((rc == "double") and "0.0" or "kNil")
                    emit_return(dv, rc)
                elseif #stmt.exps == 1 then
                    local e = stmt.exps[1]
                    if spec_ctx ~= nil and type_infer.is_num(spec_ctx.ret_type) then
                        native_emit.emit_native_return(cg, e, is_expandable(e), emit_return)
                    elseif is_expandable(e) then
                        emit_return(gen_exp(e), "CVar")
                    else
                        emit_return(gen_single(e), "CVar")
                    end
                else
                    local last = stmt.exps[#stmt.exps]
                    if is_expandable(last) then
                        -- 前缀逐个求值存入数组临时量，再用 FlCombineMulti 展开最后的多值
                        local nprefix = #stmt.exps - 1
                        temp_counter = temp_counter + 1
                        local arr = "flua_retarr_" .. tostring(temp_counter)
                        temps[#temps + 1] = "CVar " .. arr .. "[" .. tostring(nprefix) .. "];"
                        for i = 1, nprefix do
                            emit(arr .. "[" .. tostring(i - 1) .. "] = " .. gen_single(stmt.exps[i]) .. ";")
                        end
                        emit_return("FlCombineMulti(_S, " .. tostring(nprefix) .. ", " .. arr .. ", " .. gen_exp(last) .. ")", "CVar")
                    else
                        local vals = {}
                        for i = 1, #stmt.exps do
                            vals[#vals + 1] = gen_single(stmt.exps[i])
                        end
                        emit_return("FlMakeMulti(_S, " .. tostring(#vals) .. ", " .. table.concat(vals, ", ") .. ")", "CVar")
                    end
end
            elseif tag == "goto" then
                local cname = nil
                for fi = #label_stack, 1, -1 do
                    if label_stack[fi][stmt.name] ~= nil then
                        cname = label_stack[fi][stmt.name]
                        break
                    end
end
                if cname == nil then
                    error("no visible label '" .. stmt.name .. "' for <goto> at " .. tostring(stmt.line) .. ":" .. tostring(stmt.col))
end
                emit("goto " .. cname .. ";")
            elseif tag == "label" then
                local cname = nil
                if #label_stack > 0 then
                    cname = label_stack[#label_stack][stmt.name]
end
                if cname == nil then
                    error("label '" .. stmt.name .. "' is not visible in this block at " .. tostring(stmt.line) .. ":" .. tostring(stmt.col))
end
                emit(cname .. ": ;")
            elseif tag == "break" then
                emit("break;")
            elseif tag == "continue" then
                local top = loop_stack[#loop_stack]
                if top ~= nil and top.cont ~= nil then
                    emit("goto " .. top.cont .. ";")
                else
                    emit("continue;")
end
            elseif tag == "empty" then
                -- 空语句无代码
            else
                error("unsupported statement in codegen: " .. tostring(tag))
            end
        end

        gen_block = function(stmts, tail)
            emit("{")
            -- 本块直属标签先登记 C 名（与种子 CompileStmtBlock 的 flua_L_<name>_<n> 命名同形）
            local frame = {}
            for i = 1, #stmts do
                local st = stmts[i]
                if st.tag == "label" then
                    label_counter = label_counter + 1
                    frame[st.name] = "flua_L_" .. sanitize(st.name) .. "_" .. tostring(label_counter)
end
            end
            label_stack[#label_stack + 1] = frame
            for i = 1, #stmts do
                gen_stmt(stmts[i])
            end
            label_stack[#label_stack] = nil
            if tail ~= nil then
                tail()
            end
            emit("}")
        end

        cg.emit = emit
        cg.new_temp = new_temp
        cg.new_typed_temp = new_typed_temp
        cg.gen_single = gen_single
        cg.gen_exp = gen_exp
        cg.gen_block = gen_block
        cg.loop_stack = loop_stack

        if not is_chunk then
            for i = 1, #funcnode.info.params do
                local b = funcnode.info.params[i]
                if b.boxed then
                    emit("CVar * " .. b.boxname .. " = FlAllocUpvalueBox(_S, FL_IN_CONST_INIT);")
                    emit("FlStoreUpvalueBox(_S, " .. b.boxname .. ", " .. b.cname .. ");")
end
            end
            if funcnode.vararg and ctx.vararg_binding ~= nil and ctx.vararg_binding.boxed then
                emit("CVar * " .. ctx.vararg_binding.boxname .. " = FlAllocUpvalueBox(_S, FL_IN_CONST_INIT);")
                emit("FlStoreUpvalueBox(_S, " .. ctx.vararg_binding.boxname .. ", __fakelua_vararg_0);")
            end
            gen_block(funcnode.block)
        end

        return {
            lines = lines,
            temps = temps,
            gen_stmt = gen_stmt,
            emit = emit,
            new_temp = new_temp,
        }
    end

    -- 先生成所有函数体（副作用：登记字符串 intern），再按固定顺序组装翻译单元
    local bodies = {}
    local spec_bodies = {}
    for i = 1, #all_funcs do
        local f = all_funcs[i]
        local mi = ir.math_by_cname[f.cname]
        if mi ~= nil then
            spec_bodies[f] = {}
            local nspecs = 1 << #mi.indices
            for bm = 0, nspecs - 1 do
                spec_bodies[f][bm] = generate_body(f, f.info.ctx, false, {
                    bitmask = bm,
                    ret_type = mi.ret_types[bm],
                    snap = mi.snapshots[bm],
                    btypes = mi.binding_types[bm],
                    is_dyn = false,
                })
            end
            bodies[f] = generate_body(f, f.info.ctx, false, { is_dyn = true })
        else
            bodies[f] = generate_body(f, f.info.ctx, false, nil)
        end
    end
    local chunk_body = generate_body(nil, chunk_ctx, true, nil)
    for i = 1, #chunk.stmts do
        local stmt = chunk.stmts[i]
        if stmt.tag == "local" or stmt.tag == "localfunc" then
            chunk_body.gen_stmt(stmt)
        end
    end

    local function spec_entry_lines(display, decl_line)
        local ls = {}
        ls[#ls + 1] = "#undef FL_SPEC_NAME"
        ls[#ls + 1] = "#undef FL_SPEC_FILE"
        ls[#ls + 1] = "#undef FL_SPEC_LINE"
        ls[#ls + 1] = "#define FL_SPEC_NAME " .. c_escape(display)
        ls[#ls + 1] = "#define FL_SPEC_FILE fl_lua_file"
        ls[#ls + 1] = "#define FL_SPEC_LINE " .. tostring(decl_line)
        ls[#ls + 1] = "#if FL_SPEC_TRACK_FRAME"
        ls[#ls + 1] = "FlLuaFrame __fl_saved_frame;"
        ls[#ls + 1] = "FL_LUA_PUSH(" .. c_escape(display) .. ", " .. tostring(decl_line) .. ", &__fl_saved_frame);"
        ls[#ls + 1] = "#endif"
        return ls
    end

    local function spec_exit_lines()
        return {
            "#undef FL_SPEC_NAME",
            "#undef FL_SPEC_FILE",
            "#undef FL_SPEC_LINE",
            "#define FL_SPEC_NAME ((const char *)0)",
            "#define FL_SPEC_FILE ((const char *)0)",
            "#define FL_SPEC_LINE 0",
        }
    end

    -- Stream to file when opts.out_path is set to avoid >1MB Lua heap blocks on huge TUs.
    local out = {}
    local out_file = nil
    local out_first = true
    if opts ~= nil and opts.out_path ~= nil then
        out_file = io.open(opts.out_path, "w")
        if out_file == nil then
            error("cannot write " .. tostring(opts.out_path))
        end
    end
    local function puts(s)
        if out_file ~= nil then
            if not out_first then
                out_file:write("\n")
            end
            out_first = false
            out_file:write(s)
        else
            out[#out + 1] = s
        end
    end
    local function puts_all(list)
        for i = 1, #list do
            local line = list[i]
            if string.sub(line, 1, 1) == "#" then
                puts(line)
            else
                puts("    " .. line)
            end
        end
    end

    puts("// Generated by FakeLua selfhost compiler")
    -- TCC JIT uses -nostdinc/-nostdlib; emit the same freestanding preamble as seed c_gen.
    puts("#if defined(__TINYC__) || defined(FAKELUA_FREESTANDING)")
    local freestanding = [=[
/* ---- stddef ---- */
typedef __SIZE_TYPE__ size_t;
typedef __PTRDIFF_TYPE__ ptrdiff_t;
#ifndef NULL
#define NULL ((void *)0)
#endif

/* ---- stdbool ---- */
#ifndef __bool_true_false_are_defined
#define __bool_true_false_are_defined 1
typedef _Bool bool;
#define true 1
#define false 0
#endif

/* ---- stdint ---- */
typedef signed char int8_t;
typedef short int16_t;
typedef int int32_t;
typedef long long int64_t;
typedef unsigned char uint8_t;
typedef unsigned short uint16_t;
typedef unsigned int uint32_t;
typedef unsigned long long uint64_t;
#ifdef __INTPTR_TYPE__
typedef __INTPTR_TYPE__ intptr_t;
typedef __UINTPTR_TYPE__ uintptr_t;
#else
typedef long long intptr_t;
typedef unsigned long long uintptr_t;
#endif
#ifndef INT64_MAX
#define INT8_MAX 127
#define INT8_MIN (-128)
#define UINT8_MAX 255
#define INT16_MAX 32767
#define INT16_MIN (-32768)
#define UINT16_MAX 65535
#define INT32_MAX 2147483647
#define INT32_MIN (-2147483647-1)
#define UINT32_MAX 4294967295U
#define INT64_MAX 9223372036854775807LL
#define INT64_MIN (-INT64_MAX-1)
#define UINT64_MAX 18446744073709551615ULL
#endif

/* ---- stdarg (TinyCC builtins from tccdefs; __va_arg provided by host) ---- */
typedef __builtin_va_list va_list;
#define va_start __builtin_va_start
#define va_arg __builtin_va_arg
#define va_copy __builtin_va_copy
#define va_end __builtin_va_end

/* ---- assert ---- */
#define assert(cond) ((void)((cond) ? 0 : (abort(), 0)))

/* ---- math (decls only; symbols bound via tcc_add_symbol) ---- */
#ifndef HUGE_VAL
#define HUGE_VAL (1.0 / 0.0)
#endif
#ifndef INFINITY
#define INFINITY ((float)(1.0 / 0.0))
#endif
#ifndef NAN
#define NAN ((float)(0.0 / 0.0))
#endif
double floor(double);
double ceil(double);
double fabs(double);
double fmod(double, double);
double pow(double, double);
double sqrt(double);
double sin(double);
double cos(double);
double tan(double);
double sinh(double);
double cosh(double);
double tanh(double);
double asin(double);
double acos(double);
double atan(double);
double atan2(double, double);
double exp(double);
double log(double);
double log2(double);
double log10(double);
double modf(double, double *);
double ldexp(double, int);
double frexp(double, int *);
double trunc(double);
double round(double);
/* TCC does not implement these as real builtins in -nostdlib mode. */
#ifndef isnan
#define isnan(x) ((x) != (x))
#endif
#ifndef isinf
#define isinf(x) (!isnan(x) && isnan((x) - (x)))
#endif
#ifndef isfinite
#define isfinite(x) (((x) - (x)) == 0)
#endif

/* ---- string / memory ---- */
void *memcpy(void *, const void *, size_t);
void *memmove(void *, const void *, size_t);
void *memset(void *, int, size_t);
int memcmp(const void *, const void *, size_t);
void *memchr(const void *, int, size_t);
size_t strlen(const char *);
int strcmp(const char *, const char *);
int strncmp(const char *, const char *, size_t);

/* ---- stdio ---- */
int snprintf(char *, size_t, const char *, ...);
int sprintf(char *, const char *, ...);

/* ---- stdlib ---- */
void abort(void);
void *malloc(size_t);
void *calloc(size_t, size_t);
void *realloc(void *, size_t);
void free(void *);
int abs(int);
long labs(long);
long long llabs(long long);
int rand(void);
void srand(unsigned);
#ifndef RAND_MAX
#define RAND_MAX 2147483647
#endif

/* ---- time ---- */
typedef long time_t;
typedef long clock_t;
time_t time(time_t *);
clock_t clock(void);
]=]
    puts(freestanding)
    puts("#else")
    puts("#include <assert.h>")
    puts("#include <math.h>")
    puts("#include <stdarg.h>")
    puts("#include <stdbool.h>")
    puts("#include <stdint.h>")
    puts("#include <stdio.h>")
    puts("#include <stdlib.h>")
    puts("#include <string.h>")
    puts("#include <time.h>")
    puts("#endif")
    for i = 1, #sid_list do
        puts("static int64_t __fakelua_cache_sid_" .. tostring(i - 1) .. ";")
    end
    puts("static void * _S;")
    puts("static bool __fakelua_init_flag__ = false;")
    puts("static void * fl_temp_heap;")
    puts("static void * fl_const_heap;")
    puts("static const char *fl_lua_file;")
    puts("#line 1 \"src/compile/c_runtime_cov.h\"")
    puts(runtime_header)
    puts("#line 1 \"<fakelua-generated>\"")
    puts("static const CVar kNil = (CVar){.type_ = VAR_NIL};")
    puts("static const CVar kTrue = (CVar){.type_ = VAR_BOOL, .data_.b = true};")
    puts("static const CVar kFalse = (CVar){.type_ = VAR_BOOL, .data_.b = false};")
    spec_emit.emit_table_spec_types(ir, puts, intern, c_escape)

    local file_locals, chunk_localfunc_names = emit_file_globals(chunk, ir, puts)

    local sym_prefix = (opts ~= nil and opts.symbol_prefix ~= nil) and opts.symbol_prefix or ""
    local fn_storage = (sym_prefix ~= "") and "static " or ""
    emit_func_decls(all_funcs, ir, puts, fn_storage)

    -- chunk 函数
    puts(fn_storage .. "CVar __fakelua_init(VarClosure *_CL) {")
    puts("    if (fl_const_alloc != &fl_const_alloc_false) __fakelua_init_flag__ = true;")
    puts("    fl_lua_loc.file = fl_lua_file;")
    puts("    FakeluaRegisterLuaLoc(_S, FAKELUA_JIT_TYPE, &fl_lua_loc);")
    puts_all(spec_entry_lines("(main chunk)", 1))
    for i = 1, #chunk_body.temps do
        puts(chunk_body.temps[i])
    end
    for i = 1, #file_locals do
        if not type_infer.is_num(ir.global_const_vars[file_locals[i]]) then
            puts(file_locals[i].cname .. " = (CVar){.type_ = VAR_NIL};")
        end
    end
    puts_all(chunk_body.lines)
    puts("__fakelua_init_flag__ = true;")
    puts("#if FL_SPEC_TRACK_FRAME")
    puts("    FL_LUA_POP(&__fl_saved_frame);")
    puts("#endif")
    puts("return kNil;")
    puts_all(spec_exit_lines())
    puts("}")

    local function display_of(f)
        if f.display_name ~= nil then
            local d = f.display_name
            -- 无 package 声明时种子 package 为空；自举默认 "main"。展示层剥掉 main. 前缀对齐种子。
            -- 显式 package "main" 时种子保留 main. 前缀，这里同样保留。
            if not chunk.package_explicit and string.sub(d, 1, 5) == "main." then
                return string.sub(d, 6)
            end
            return d
        end
        if f.lua_qualified ~= nil then
            local d = f.lua_qualified
            if not chunk.package_explicit and string.sub(d, 1, 5) == "main." then
                return string.sub(d, 6)
            end
            return d
        end
        return "(anonymous)"
    end

    emit_func_impls(all_funcs, bodies, spec_bodies, ir, puts, puts_all, spec_entry_lines, spec_exit_lines, display_of, fn_storage)

    emit_fn_map(all_funcs, ir, puts, c_escape, display_of)
    puts("void *" .. sym_prefix .. "__fakelua_bind(void *s, void *temp, void *constant, const char *file, int64_t (*intern)(void *, const char *, size_t), void *active_loc, const void *vm_ver, void *lua_frames, int *lua_depth, const void *const_alloc) {")
    puts("    _S = s; fl_temp_heap = temp; fl_const_heap = constant; fl_lua_file = file;")
    puts("    if (active_loc) { fl_active_loc = (FlLuaLoc *) active_loc; fl_active_base = fl_active_loc; }")
    puts("    if (vm_ver) fl_vm_version = (const uint64_t *) vm_ver;")
    puts("    if (lua_frames) fl_lua_frames = (FlLuaFrame *) lua_frames;")
    puts("    if (lua_depth) fl_lua_depth = lua_depth;")
    puts("    if (const_alloc) fl_const_alloc = (const bool *) const_alloc;")
    puts("#if !FL_SPEC_TRACK_FRAME")
    puts("    if (fl_lua_fn_map_n > 0) FakeluaRegisterFnMap((State *) s, &fl_lua_loc, fl_lua_fn_map, fl_lua_fn_map_n, file);")
    puts("#endif")
    for i = 1, #sid_list do
        puts("    __fakelua_cache_sid_" .. tostring(i - 1) .. " = intern(s, " .. c_escape(sid_list[i]) .. ", " .. tostring(#sid_list[i]) .. ");")
    end
    puts("    return &fl_lua_loc;")
    puts("}")

    -- AOT 清单（与 CGen 的 __fakelua_aot_manifest 同格式；按名排序保证确定性）
    local entries = {}
    local function add_entry(name, f)
        entries[#entries + 1] = { name = name, addr = f.cname, params = func_params_count_of(f), vararg = f.vararg }
    end
    for i = 1, #all_funcs do
        local f = all_funcs[i]
        if f.lua_qualified ~= nil then
            add_entry(f.lua_bare, f)
            add_entry(f.lua_qualified, f)
        elseif chunk_localfunc_names[f] ~= nil then
            -- 文件级 local function 只在本 chunk 内按名可见；宿主 Call 会回退查找此前缀。
            add_entry("#chunklocal:" .. chunk_localfunc_names[f], f)
            add_entry("#chunklocal:" .. package_name .. "." .. chunk_localfunc_names[f], f)
        else
            add_entry(f.cname, f)
        end
    end
    entries[#entries + 1] = { name = "__fakelua_init", addr = "__fakelua_init", params = 0, vararg = false }
    table.sort(entries, function(a, b)
        return parser.str_less(a.name, b.name)
    end)
    puts("typedef struct FlAotFunction { const char *lua_name; const void *addr; int params_count; int is_vararg; } FlAotFunction;")
    puts("const FlAotFunction " .. sym_prefix .. "__fakelua_aot_manifest[] = {")
    for i = 1, #entries do
        local e = entries[i]
        puts("    {" .. c_escape(e.name) .. ", (const void *)" .. e.addr .. ", " .. tostring(e.params) .. ", " .. (e.vararg and "1" or "0") .. "},")
    end
    puts("};")
    puts("const unsigned int " .. sym_prefix .. "__fakelua_aot_manifest_count = " .. tostring(#entries) .. ";")

    -- 返回段列表而非拼好的大字符串：完整 TU 可超 arena 单块上限（1MB），
    -- 调用方逐段写出，避免一次性 table.concat 的大分配。
    -- 若 opts.out_path 已流式写出，则关闭文件并返回哨兵表。
    if out_file ~= nil then
        out_file:close()
        return { streamed = true, path = opts.out_path }
    end
    return out
end
