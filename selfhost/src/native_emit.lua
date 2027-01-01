-- 原生类型（int64_t / double / bool）与表结构特化 C 代码发射辅助（对齐 CGen）。

package "native_emit"

local TI_INT, TI_FLOAT, TI_DYNAMIC = "INT", "FLOAT", "DYNAMIC"

function format_c_int64(v)
    if v == nil then return "0" end
    if v == math.mininteger then return "(-9223372036854775807LL - 1LL)" end
    if v > 2147483647 or v < -2147483648 then return tostring(v) .. "LL" end
    return tostring(v)
end

function format_c_double(d)
    if d ~= d then return "((float)(0.0 / 0.0))" end
    if d == math.huge then return "(1.0 / 0.0)" end
    if d == -math.huge then return "(-(1.0 / 0.0))" end
    local s = string.format("%.17g", d)
    if string.find(s, ".", 1, true) == nil and string.find(s, "e", 1, true) == nil and string.find(s, "E", 1, true) == nil then
        s = s .. ".0"
    end
    return s
end

function get_binding_type(cg, b)
    if cg.is_dyn or b == nil or b.boxed then return TI_DYNAMIC end
    if b.kind == "filelocal" then
        return cg.ir.global_const_vars[b] or TI_DYNAMIC
    end
    return cg.btypes[b] or TI_DYNAMIC
end

function get_type(cg, node)
    if cg.is_dyn or node == nil then return TI_DYNAMIC end
    local tag = node.tag
    if tag == "paren" then return get_type(cg, node.e) end
    if tag == "number" then
        local info = table_spec.classify_const_number(node)
        if info ~= nil and table_spec.const_number_is_int_value(info, node) then return TI_INT end
        return TI_FLOAT
    elseif tag == "ident" then
        local ref = node.ref
        if ref == nil then return TI_DYNAMIC end
        if ref.kind == "local" then return get_binding_type(cg, ref.binding) end
        if ref.kind == "filelocal" then return cg.ir.global_const_vars[ref.binding] or TI_DYNAMIC end
        return TI_DYNAMIC
    elseif tag == "binop" then
        local op = node.op
        local lt = get_type(cg, node.l)
        local rt = get_type(cg, node.r)
        if op == "or" then
            if node.l.tag == "binop" and node.l.op == "and" then
                local v1t = get_type(cg, node.l.r)
                if type_infer.is_num(v1t) and type_infer.is_num(rt) then
                    return (v1t == rt) and v1t or TI_FLOAT
                end
                return TI_DYNAMIC
            end
            if type_infer.is_num(lt) and type_infer.is_num(rt) then return lt end
            return TI_DYNAMIC
        end
        return type_infer.binop_result(op, lt, rt)
    elseif tag == "unop" then
        if node.op == "#" then return TI_INT end
        local rt = get_type(cg, node.e)
        if node.op == "-" then
            local info = table_spec.classify_const_number(node)
            if info ~= nil then
                return table_spec.const_number_is_int_value(info, node) and TI_INT or TI_FLOAT
            end
            return type_infer.is_num(rt) and rt or TI_DYNAMIC
        elseif node.op == "~" then
            return type_infer.is_num(rt) and TI_INT or TI_DYNAMIC
        end
        return TI_DYNAMIC
    elseif tag == "call" then
        return cg.snap[node] or TI_DYNAMIC
    end
    return TI_DYNAMIC
end

local cmp_op_c = {
    ["<"] = "<", ["<="] = "<=", [">"] = ">", [">="] = ">=", ["=="] = "==", ["~="] = "!=",
}

function format_native_cmp(left, right, lt, rt, op)
    local cop = cmp_op_c[op]
    if lt == rt then
        return "(" .. left .. ") " .. cop .. " (" .. right .. ")"
    end
    local left_is_int = (lt == TI_INT)
    local integer = left_is_int and left or right
    local floating = left_is_int and right or left
    if op == "==" or op == "~=" then
        local eq = "FlIntFloatEqual((" .. integer .. "), (" .. floating .. "))"
        return (op == "==") and eq or ("!(" .. eq .. ")")
    end
    local rel
    if left_is_int then
        rel = "FlCompareIntDouble((" .. integer .. "), (" .. floating .. ")) " .. cop .. " 0"
    else
        rel = "0 " .. cop .. " FlCompareIntDouble((" .. integer .. "), (" .. floating .. "))"
    end
    return "(!isnan((" .. floating .. ")) && (" .. rel .. "))"
end

function is_pure_native_numeric(cg, node)
    if node == nil then return false end
    local tag = node.tag
    if tag == "number" then return true end
    if tag == "paren" then return is_pure_native_numeric(cg, node.e) end
    if tag == "ident" then
        return type_infer.is_num(get_type(cg, node))
    end
    if tag == "unop" then
        if node.op == "-" then return is_pure_native_numeric(cg, node.e) end
        if node.op == "~" then
            return get_type(cg, node.e) == TI_INT and is_pure_native_numeric(cg, node.e)
        end
        return false
    end
    if tag == "binop" then
        local op = node.op
        if op == "+" or op == "-" or op == "*" or op == "/" or op == "^" then
            return is_pure_native_numeric(cg, node.l) and is_pure_native_numeric(cg, node.r)
        end
        if op == "//" then
            return get_type(cg, node) == TI_FLOAT and is_pure_native_numeric(cg, node.l) and is_pure_native_numeric(cg, node.r)
        end
        if op == "&" or op == "|" or op == "~" then
            return get_type(cg, node.l) == TI_INT and get_type(cg, node.r) == TI_INT
                and is_pure_native_numeric(cg, node.l) and is_pure_native_numeric(cg, node.r)
        end
        return false
    end
    return false
end


local function resolve_direct_math_callee(cg, fc)
    if fc.method ~= nil then return nil end
    local fn = fc.func
    if fn == nil or fn.tag ~= "ident" or fn.ref == nil then return nil end
    local target = nil
    if fn.ref.kind == "filefunc" then
        target = fn.ref.func
    elseif fn.ref.kind == "filelocal" and fn.ref.binding ~= nil and fn.ref.binding.funcnode ~= nil then
        target = fn.ref.binding.funcnode
    end
    if target == nil or target.vararg then return nil end
    local mi = cg.ir.math_by_cname[target.cname]
    if mi == nil then return nil end
    if #fc.args ~= #target.info.params then return nil end
    return target, mi
end

local function infer_call_bitmask(cg, fc, mi)
    local bm = 0
    for i = 1, #mi.indices do
        local pos = mi.indices[i] + 1
        local at = get_type(cg, fc.args[pos])
        if at == TI_FLOAT then
            bm = bm | (1 << (i - 1))
        elseif at ~= TI_INT then
            return nil
        end
    end
    return bm
end

local function try_compile_native_spec_call(cg, fc)
    local target, mi = resolve_direct_math_callee(cg, fc)
    if target == nil then return nil end
    local bm = infer_call_bitmask(cg, fc, mi)
    if bm == nil then return nil end
    local ret_t = mi.ret_types[bm]
    if not type_infer.is_num(ret_t) then return nil end

    local saved = { #cg.lines, #cg.temps }
    local math_set = {}
    for i = 1, #mi.indices do math_set[mi.indices[i] + 1] = true end
    local cargs = {}
    for i = 1, #fc.args do
        if math_set[i] then
            local na = compile_numeric_exp(cg, fc.args[i])
            if na == nil then while #cg.lines > saved[1] do cg.lines[#cg.lines] = nil end; while #cg.temps > saved[2] do cg.temps[#cg.temps] = nil end; return nil end
            cargs[#cargs + 1] = na
        else
            cargs[#cargs + 1] = cg.gen_single(fc.args[i])
        end
    end
    local sn = type_infer.spec_func_name(target.cname, mi.indices, bm)
    local ntmp = cg.new_typed_temp("flua_native", type_infer.ret_ctype(ret_t))
    cg.emit(ntmp .. " = " .. sn .. "(" .. table.concat(cargs, ", ") .. ");")
    return ntmp
end

function try_compile_spec_direct_call(cg, fc)
    if cg.is_dyn then return nil end
    local target, mi = resolve_direct_math_callee(cg, fc)
    if target == nil then return nil end
    local bm = infer_call_bitmask(cg, fc, mi)
    if bm == nil then return nil end

    local saved = { #cg.lines, #cg.temps }
    local math_set = {}
    for i = 1, #mi.indices do math_set[mi.indices[i] + 1] = true end
    local cargs = {}
    for i = 1, #fc.args do
        if math_set[i] then
            local na = compile_numeric_exp(cg, fc.args[i])
            if na == nil then while #cg.lines > saved[1] do cg.lines[#cg.lines] = nil end; while #cg.temps > saved[2] do cg.temps[#cg.temps] = nil end; return nil end
            cargs[#cargs + 1] = na
        else
            cargs[#cargs + 1] = cg.gen_single(fc.args[i])
        end
    end
    local sn = type_infer.spec_func_name(target.cname, mi.indices, bm)
    local call_expr = sn .. "(" .. table.concat(cargs, ", ") .. ")"
    local tmp = cg.new_typed_temp("flua_call")
    local ret_t = mi.ret_types[bm]
    if type_infer.is_num(ret_t) then
        local ntmp = cg.new_typed_temp("flua_native", type_infer.ret_ctype(ret_t))
        cg.emit(ntmp .. " = " .. call_expr .. ";")
        cg.emit(tmp .. " = " .. type_infer.box_native(ntmp, ret_t) .. ";")
    else
        cg.emit(tmp .. " = " .. call_expr .. ";")
    end
    return tmp
end

local function to_int_operand(cg, node, native_op)
    local t = get_type(cg, node)
    if t == TI_INT then return "(int64_t)(" .. native_op .. ")" end
    if t == TI_FLOAT then
        local itmp = cg.new_typed_temp("flua_native", "int64_t")
        cg.emit(itmp .. " = FlToIntChecked((" .. native_op .. "), &fl_spec_hint);")
        return itmp
    end
    return nil
end

local function compile_raw_native_arith(cg, left, right, op, result_type)
    local ln = compile_numeric_exp(cg, left)
    if ln == nil then return nil end
    local rn = compile_numeric_exp(cg, right)
    if rn == nil then return nil end

    if op == "+" then
        if result_type == TI_INT then return "(int64_t)((uint64_t)(" .. ln .. ") + (uint64_t)(" .. rn .. "))" end
        return "((" .. ln .. ") + (" .. rn .. "))"
    elseif op == "-" then
        if result_type == TI_INT then return "(int64_t)((uint64_t)(" .. ln .. ") - (uint64_t)(" .. rn .. "))" end
        return "((" .. ln .. ") - (" .. rn .. "))"
    elseif op == "*" then
        if result_type == TI_INT then return "(int64_t)((uint64_t)(" .. ln .. ") * (uint64_t)(" .. rn .. "))" end
        return "((" .. ln .. ") * (" .. rn .. "))"
    elseif op == "/" then
        return "((double)(" .. ln .. ") / (double)(" .. rn .. "))"
    elseif op == "^" then
        return "pow((double)(" .. ln .. "), (double)(" .. rn .. "))"
    elseif op == "//" then
        if result_type == TI_INT then
            local ntmp = cg.new_typed_temp("flua_native", "int64_t")
            cg.emit(ntmp .. " = FlFloorDivInt((" .. ln .. "), (" .. rn .. "), &fl_spec_hint);")
            return ntmp
        end
        return "floor((double)(" .. ln .. ") / (double)(" .. rn .. "))"
    elseif op == "%" then
        if result_type == TI_INT then
            local ntmp = cg.new_typed_temp("flua_native", "int64_t")
            cg.emit(ntmp .. " = FlModInt((" .. ln .. "), (" .. rn .. "), &fl_spec_hint);")
            return ntmp
        end
        local ntmp = cg.new_typed_temp("flua_native", "double")
        cg.emit(ntmp .. " = FlModFloat((double)(" .. ln .. "), (double)(" .. rn .. "));")
        return ntmp
    elseif op == "&" or op == "|" or op == "~" or op == "<<" or op == ">>" then
        local li = to_int_operand(cg, left, ln)
        if li == nil then return nil end
        local ri = to_int_operand(cg, right, rn)
        if ri == nil then return nil end
        if op == "&" then return "((" .. li .. ") & (" .. ri .. "))" end
        if op == "|" then return "((" .. li .. ") | (" .. ri .. "))" end
        if op == "~" then return "((" .. li .. ") ^ (" .. ri .. "))" end
        if op == "<<" then
            local ntmp = cg.new_typed_temp("flua_native", "int64_t")
            cg.emit(ntmp .. " = FlLShiftInt((" .. li .. "), (" .. ri .. "));")
            return ntmp
        end
        if op == ">>" then
            local ntmp = cg.new_typed_temp("flua_native", "int64_t")
            cg.emit(ntmp .. " = FlRShiftInt((" .. li .. "), (" .. ri .. "));")
            return ntmp
        end
    end
    return nil
end

local function compile_raw_native_unop(cg, right, op, operand_type)
    if (op == "-" or op == "~") and type_infer.is_num(operand_type) then
        local rn = compile_numeric_exp(cg, right)
        if rn == nil then return nil end
        if op == "-" then
            if operand_type == TI_INT then return "(int64_t)(0ULL - (uint64_t)(" .. rn .. "))" end
            return "(-(" .. rn .. "))"
        end
        if op == "~" then
            if operand_type == TI_FLOAT then
                local itmp = cg.new_typed_temp("flua_native", "int64_t")
                cg.emit(itmp .. " = FlToIntChecked((" .. rn .. "), &fl_spec_hint);")
                return "(~(" .. itmp .. "))"
            end
            return "(~((int64_t)(" .. rn .. ")))"
        end
    end
    return nil
end

function compile_numeric_exp(cg, node)
    if node == nil then return nil end
    local info = table_spec.classify_const_number(node)
    if info ~= nil then
        if table_spec.const_number_is_int_value(info, node) then
            return format_c_int64(info.int_value)
        end
        return format_c_double(table_spec.const_number_to_double(info, node))
    end

    local tag = node.tag
    if tag == "paren" then
        return compile_numeric_exp(cg, node.e)
    elseif tag == "ident" then
        local ref = node.ref
        if ref == nil then return nil end
        if ref.kind == "local" then
            local b = ref.binding
            if b.boxed then return nil end
            local bt = get_binding_type(cg, b)
            if type_infer.is_num(bt) then return b.cname end
            local nt = cg.snap[node]
            if nt == TI_FLOAT then return b.cname .. ".data_.f" end
            if nt == TI_INT then return b.cname .. ".data_.i" end
            return nil
        elseif ref.kind == "filelocal" then
            local ft = cg.ir.global_const_vars[ref.binding]
            if type_infer.is_num(ft) then return ref.binding.cname end
            return nil
        end
        return nil
    elseif tag == "call" then
        if not type_infer.is_num(get_type(cg, node)) then return nil end
        return try_compile_native_spec_call(cg, node)
    elseif tag == "binop" then
        local op = node.op
        if op == "and" then
            if not type_infer.is_num(get_type(cg, node.l)) or not type_infer.is_num(get_type(cg, node.r)) then return nil end
            local ln = compile_numeric_exp(cg, node.l)
            if ln == nil then return nil end
            return compile_numeric_exp(cg, node.r)
        elseif op == "or" then
            if node.l.tag == "binop" and node.l.op == "and" then
                local cond, val1, val2 = node.l.l, node.l.r, node.r
                local rt = get_type(cg, node)
                if not type_infer.is_num(rt) or not type_infer.is_num(get_type(cg, val1)) or not type_infer.is_num(get_type(cg, val2)) then
                    return nil
                end
                local cb = try_compile_native_bool(cg, cond, false)
                local cstr = (cb ~= nil) and ("(" .. cb .. ")") or ("FlIsTrue(" .. cg.gen_single(cond) .. ")")
                local rtmp = cg.new_typed_temp("flua_ternary", type_infer.ret_ctype(rt))
                cg.emit("if (" .. cstr .. ") {")
                local v1 = compile_numeric_exp(cg, val1)
                if v1 == nil then return nil end
                cg.emit("    " .. rtmp .. " = " .. v1 .. ";")
                cg.emit("} else {")
                local v2 = compile_numeric_exp(cg, val2)
                if v2 == nil then return nil end
                cg.emit("    " .. rtmp .. " = " .. v2 .. ";")
                cg.emit("}")
                return rtmp
            end
            if not type_infer.is_num(get_type(cg, node.l)) or not type_infer.is_num(get_type(cg, node.r)) then return nil end
            return compile_numeric_exp(cg, node.l)
        end
        local rt = get_type(cg, node)
        if not type_infer.is_num(rt) then rt = cg.snap[node] or TI_DYNAMIC end
        if not type_infer.is_num(rt) then return nil end
        return compile_raw_native_arith(cg, node.l, node.r, op, rt)
    elseif tag == "unop" then
        if node.op == "#" then
            local oc = cg.gen_single(node.e)
            local ntmp = cg.new_typed_temp("flua_native", "int64_t")
            cg.emit(ntmp .. " = FlLenInt((" .. oc .. "), &fl_spec_hint);")
            return ntmp
        end
        return compile_raw_native_unop(cg, node.e, node.op, get_type(cg, node.e))
    end
    return nil
end

function try_compile_native_expr(cg, node)
    if cg.is_dyn then return nil end
    local saved = { #cg.lines, #cg.temps }
    local res = compile_numeric_exp(cg, node)
    if res ~= nil then return res end
    while #cg.lines > saved[1] do cg.lines[#cg.lines] = nil end; while #cg.temps > saved[2] do cg.temps[#cg.temps] = nil end
    return nil
end

function compile_native_arith_cvar(cg, node)
    if cg.is_dyn then return nil end
    local op = node.op
    local lt = get_type(cg, node.l)
    local rt = get_type(cg, node.r)
    if not type_infer.is_num(lt) or not type_infer.is_num(rt) then return nil end
    local res_t = type_infer.binop_result(op, lt, rt)
    if not type_infer.is_num(res_t) then return nil end
    local saved = { #cg.lines, #cg.temps }
    local ne = compile_raw_native_arith(cg, node.l, node.r, op, res_t)
    if ne == nil then while #cg.lines > saved[1] do cg.lines[#cg.lines] = nil end; while #cg.temps > saved[2] do cg.temps[#cg.temps] = nil end; return nil end
    local tmp = cg.new_typed_temp("flua_op")
    cg.emit(tmp .. " = " .. type_infer.box_native(ne, res_t) .. ";")
    return tmp
end

function compile_native_cmp_cvar(cg, node)
    if cg.is_dyn then return nil end
    local op = node.op
    if cmp_op_c[op] == nil then return nil end
    local lt = get_type(cg, node.l)
    local rt = get_type(cg, node.r)
    if not type_infer.is_num(lt) or not type_infer.is_num(rt) then return nil end
    local saved = { #cg.lines, #cg.temps }
    local ln = compile_numeric_exp(cg, node.l)
    if ln == nil then while #cg.lines > saved[1] do cg.lines[#cg.lines] = nil end; while #cg.temps > saved[2] do cg.temps[#cg.temps] = nil end; return nil end
    local rn = compile_numeric_exp(cg, node.r)
    if rn == nil then while #cg.lines > saved[1] do cg.lines[#cg.lines] = nil end; while #cg.temps > saved[2] do cg.temps[#cg.temps] = nil end; return nil end
    local nb = format_native_cmp(ln, rn, lt, rt, op)
    local tmp = cg.new_typed_temp("flua_op")
    cg.emit(tmp .. " = (CVar){.type_ = VAR_BOOL, .flag_ = 0, .data_.b = (" .. nb .. ")};")
    return tmp
end

function compile_native_unop_cvar(cg, node)
    if cg.is_dyn then return nil end
    if node.op == "-" then
        local info = table_spec.classify_const_number(node)
        if info ~= nil then
            if table_spec.const_number_is_int_value(info, node) then
                return type_infer.box_native(format_c_int64(info.int_value), TI_INT)
            end
            return type_infer.box_native(format_c_double(table_spec.const_number_to_double(info, node)), TI_FLOAT)
        end
    end
    if node.op ~= "-" and node.op ~= "~" then return nil end
    local ot = get_type(cg, node.e)
    if not type_infer.is_num(ot) then return nil end
    local res_t = (node.op == "~") and TI_INT or ot
    local saved = { #cg.lines, #cg.temps }
    local ne = compile_raw_native_unop(cg, node.e, node.op, ot)
    if ne == nil then while #cg.lines > saved[1] do cg.lines[#cg.lines] = nil end; while #cg.temps > saved[2] do cg.temps[#cg.temps] = nil end; return nil end
    local tmp = cg.new_typed_temp("flua_op")
    cg.emit(tmp .. " = " .. type_infer.box_native(ne, res_t) .. ";")
    return tmp
end

function try_compile_native_bool(cg, node, require_pure)
    if cg.is_dyn or node == nil then return nil end
    if node.tag == "paren" then return try_compile_native_bool(cg, node.e, require_pure) end
    if node.tag == "unop" and node.op == "not" then
        local inner = try_compile_native_bool(cg, node.e, require_pure)
        if inner == nil then return nil end
        return "!(" .. inner .. ")"
    end
    if node.tag == "binop" then
        local op = node.op
        if op == "and" or op == "or" then return nil end
        if cmp_op_c[op] ~= nil then
            local lt = get_type(cg, node.l)
            local rt = get_type(cg, node.r)
            if not type_infer.is_num(lt) or not type_infer.is_num(rt) then return nil end
            if require_pure and (not is_pure_native_numeric(cg, node.l) or not is_pure_native_numeric(cg, node.r)) then
                return nil
            end
            local saved = { #cg.lines, #cg.temps }
            local ln = compile_numeric_exp(cg, node.l)
            if ln == nil then while #cg.lines > saved[1] do cg.lines[#cg.lines] = nil end; while #cg.temps > saved[2] do cg.temps[#cg.temps] = nil end; return nil end
            local rn = compile_numeric_exp(cg, node.r)
            if rn == nil then while #cg.lines > saved[1] do cg.lines[#cg.lines] = nil end; while #cg.temps > saved[2] do cg.temps[#cg.temps] = nil end; return nil end
            return format_native_cmp(ln, rn, lt, rt, op)
        end
    end
    return nil
end

function try_native_bool(cg, node, require_pure)
    return try_compile_native_bool(cg, node, require_pure)
end

local cmp_fn_c = {
    ["<"] = "FlCmpLt", ["<="] = "FlCmpLe", [">"] = "FlCmpGt",
    [">="] = "FlCmpGe", ["=="] = "FlCmpEq", ["~="] = "FlCmpNe",
}

function compile_cond_bool(cg, node)
    local nb = try_compile_native_bool(cg, node, false)
    if nb ~= nil then return nb end
    local cur = node
    while cur ~= nil and cur.tag == "paren" do cur = cur.e end
    if cur ~= nil and cur.tag == "unop" and cur.op == "not" then
        return "!(" .. compile_cond_bool(cg, cur.e) .. ")"
    end
    if cur ~= nil and cur.tag == "binop" and cmp_fn_c[cur.op] ~= nil then
        local l = cg.gen_single(cur.l)
        local r = cg.gen_single(cur.r)
        if cur.op == "==" or cur.op == "~=" then return cmp_fn_c[cur.op] .. "(" .. l .. ", " .. r .. ")" else return cmp_fn_c[cur.op] .. "(" .. l .. ", " .. r .. ", &fl_spec_hint)" end
    end
    return "FlIsTrue(" .. cg.gen_single(node) .. ")"
end

function emit_typed_assign(cg, b, var_type, rhs_node, rhs_cvar_opt)
    local cname = b.cname
    if rhs_node ~= nil then
        local nr = try_compile_native_expr(cg, rhs_node)
        if nr ~= nil then
            local rt = get_type(cg, rhs_node)
            if rt == TI_FLOAT and var_type == TI_INT then
                cg.emit(cname .. " = (int64_t)(" .. nr .. ");")
            elseif rt == TI_INT and var_type == TI_FLOAT then
                cg.emit(cname .. " = (double)(" .. nr .. ");")
            else
                cg.emit(cname .. " = " .. nr .. ";")
            end
            return
        end
    end
    local rhs = rhs_cvar_opt or cg.gen_single(rhs_node)
    local tmp = cg.new_typed_temp("flua_assign_tmp")
    cg.emit(tmp .. " = " .. rhs .. ";")
    if var_type == TI_FLOAT then
        cg.emit("if (__builtin_expect(!!(" .. tmp .. ".type_ == VAR_FLOAT), 1)) {")
        cg.emit("    " .. cname .. " = " .. tmp .. ".data_.f;")
        cg.emit("} else if (" .. tmp .. ".type_ == VAR_INT) {")
        cg.emit("    " .. cname .. " = (double)" .. tmp .. ".data_.i;")
        cg.emit("} else {")
        cg.emit('    FlRaise(_S, "attempt to assign non-numeric value to typed float variable", &fl_spec_hint);')
        cg.emit("}")
    else
        cg.emit("if (__builtin_expect(!!(" .. tmp .. ".type_ == VAR_INT), 1)) {")
        cg.emit("    " .. cname .. " = " .. tmp .. ".data_.i;")
        cg.emit("} else if (" .. tmp .. ".type_ == VAR_FLOAT) {")
        cg.emit("    " .. cname .. " = (int64_t)" .. tmp .. ".data_.f;")
        cg.emit("} else {")
        cg.emit('    FlRaise(_S, "attempt to assign non-numeric value to typed int variable", &fl_spec_hint);')
        cg.emit("}")
    end
end

function try_emit_typed_fornum(cg, stmt)
    if cg.is_dyn then return false end
    local bt = get_type(cg, stmt.init)
    local et = get_type(cg, stmt.limit)
    local spt = (stmt.step ~= nil) and get_type(cg, stmt.step) or TI_INT
    local typed_int = (bt == TI_INT) and (stmt.step == nil or spt == TI_INT) and type_infer.is_num(et)
    local typed_flt = (not typed_int) and type_infer.is_num(bt) and type_infer.is_num(et) and (stmt.step == nil or type_infer.is_num(spt))
    if not typed_int and not typed_flt then return false end

    local loop_type = typed_int and TI_INT or TI_FLOAT
    local type_str = (loop_type == TI_INT) and "int64_t" or "double"
    local zero_str = (loop_type == TI_INT) and "0" or "0.0"
    local cast_prefix = (loop_type == TI_INT) and "" or "(double)"

    local is_const_step = false
    local step_ival, step_fval = 1, 1.0
    if stmt.step == nil then
        is_const_step = true
    else
        local sk = table_spec.classify_const_number(stmt.step)
        if sk ~= nil then
            is_const_step = true
            if loop_type == TI_INT then
                step_ival = (sk.kind == "int") and sk.int_value or math.floor(sk.float_value)
                if step_ival == 0 then error("'for' step is zero") end
            else
                step_fval = (sk.kind == "int") and (sk.int_value * 1.0) or sk.float_value
                if step_fval == 0.0 then error("'for' step is zero") end
            end
        end
    end

    local saved = { #cg.lines, #cg.temps }
    local nb = compile_numeric_exp(cg, stmt.init)
    if nb == nil then while #cg.lines > saved[1] do cg.lines[#cg.lines] = nil end; while #cg.temps > saved[2] do cg.temps[#cg.temps] = nil end; return false end
    local ne = compile_numeric_exp(cg, stmt.limit)
    if ne == nil then while #cg.lines > saved[1] do cg.lines[#cg.lines] = nil end; while #cg.temps > saved[2] do cg.temps[#cg.temps] = nil end; return false end
    local ns = nil
    if not is_const_step then
        ns = compile_numeric_exp(cg, stmt.step)
        if ns == nil then while #cg.lines > saved[1] do cg.lines[#cg.lines] = nil end; while #cg.temps > saved[2] do cg.temps[#cg.temps] = nil end; return false end
    end
    while #cg.lines > saved[1] do cg.lines[#cg.lines] = nil end; while #cg.temps > saved[2] do cg.temps[#cg.temps] = nil end

    local float_end_to_int = (loop_type == TI_INT) and (et == TI_FLOAT)
    local ctrl = cg.new_typed_temp("flua_for_ctrl", type_str)
    local endv = cg.new_typed_temp("flua_for_end", type_str)
    local stepv = (not is_const_step) and cg.new_typed_temp("flua_for_step", type_str) or nil
    local stopv = (loop_type == TI_INT) and cg.new_typed_temp("flua_for_stop", "int") or nil
    local skipv = float_end_to_int and cg.new_typed_temp("flua_for_skip", "int") or nil
    local startedv = (loop_type == TI_FLOAT) and cg.new_typed_temp("flua_for_started", "int") or nil

    nb = compile_numeric_exp(cg, stmt.init)
    cg.emit(ctrl .. " = " .. cast_prefix .. "(" .. nb .. ");")
    ne = compile_numeric_exp(cg, stmt.limit)
    if float_end_to_int then
        local step_expr = is_const_step and format_c_int64(step_ival) or stepv
        if not is_const_step then
            ns = compile_numeric_exp(cg, stmt.step)
            cg.emit(stepv .. " = " .. ns .. ";")
            cg.emit("if (__builtin_expect(!!(" .. stepv .. " == 0), 0)) { FlRaise(_S, \"'for' step is zero\", &fl_spec_hint); }")
        end
        cg.emit(skipv .. " = FlForLimitToInt(" .. ne .. ", " .. step_expr .. ", &" .. endv .. ");")
        cg.emit("if (!" .. skipv .. ") {")
    else
        cg.emit(endv .. " = " .. cast_prefix .. "(" .. ne .. ");")
    end

    local function emit_float_for(prep, incr_next)
        cg.emit(startedv .. " = 0;")
        cg.emit("for (; " .. prep .. " && (!" .. startedv .. " || (" .. incr_next .. ")); " .. startedv .. " = 1) {")
    end

    if is_const_step then
        if loop_type == TI_INT then
            cg.emit(stopv .. " = 0;")
            if step_ival > 0 then
                cg.emit("for (; " .. ctrl .. " <= " .. endv .. " && !" .. stopv .. "; " .. ctrl .. " >= FL_INT64_MAX - " .. format_c_int64(step_ival - 1) .. " ? (" .. stopv .. " = 1) : (" .. ctrl .. " += " .. format_c_int64(step_ival) .. ")) {")
            else
                cg.emit("for (; " .. ctrl .. " >= " .. endv .. " && !" .. stopv .. "; " .. ctrl .. " <= (-9223372036854775807LL - 1LL) - (" .. format_c_int64(step_ival + 1) .. ") ? (" .. stopv .. " = 1) : (" .. ctrl .. " += " .. format_c_int64(step_ival) .. ")) {")
            end
        elseif step_fval > 0.0 then
            local incr = (step_fval == 1.0) and (ctrl .. "++") or (ctrl .. " += " .. format_c_double(step_fval))
            emit_float_for("!(" .. endv .. " < " .. ctrl .. ")", incr .. ", " .. ctrl .. " <= " .. endv)
        else
            local incr = (step_fval == -1.0) and (ctrl .. "--") or (ctrl .. " += " .. format_c_double(step_fval))
            emit_float_for("!(" .. ctrl .. " < " .. endv .. ")", incr .. ", " .. endv .. " <= " .. ctrl)
        end
    elseif not float_end_to_int then
        ns = compile_numeric_exp(cg, stmt.step)
        cg.emit(stepv .. " = " .. cast_prefix .. "(" .. ns .. ");")
        cg.emit("if (__builtin_expect(!!(" .. stepv .. " == " .. zero_str .. "), 0)) { FlRaise(_S, \"'for' step is zero\", &fl_spec_hint); }")
        if loop_type == TI_INT then
            cg.emit(stopv .. " = 0;")
            cg.emit("for (; ((" .. stepv .. " > 0) ? (" .. ctrl .. " <= " .. endv .. ") : (" .. ctrl .. " >= " .. endv .. ")) && !" .. stopv .. "; " .. stopv .. " = !FlForIntAdvance(&" .. ctrl .. ", " .. stepv .. ")) {")
        else
            emit_float_for("!((" .. stepv .. " > " .. zero_str .. ") ? (" .. endv .. " < " .. ctrl .. ") : (" .. ctrl .. " < " .. endv .. "))",
                ctrl .. " += " .. stepv .. ", (" .. stepv .. " > " .. zero_str .. ") ? (" .. ctrl .. " <= " .. endv .. ") : (" .. endv .. " <= " .. ctrl .. ")")
        end
    else
        cg.emit(stopv .. " = 0;")
        cg.emit("for (; ((" .. stepv .. " > 0) ? (" .. ctrl .. " <= " .. endv .. ") : (" .. ctrl .. " >= " .. endv .. ")) && !" .. stopv .. "; " .. stopv .. " = !FlForIntAdvance(&" .. ctrl .. ", " .. stepv .. ")) {")
    end

    local b = stmt.binding
    if b.boxed then
        cg.emit("CVar * " .. b.boxname .. " = FlAllocUpvalueBox(_S, FlInConstInit());")
        cg.emit("FlStoreUpvalueBox(_S, " .. b.boxname .. ", " .. type_infer.box_native(ctrl, loop_type) .. ");")
    else
        local inferred = cg.snap[stmt] or TI_DYNAMIC
        local use_native = (inferred == loop_type) or (loop_type == TI_INT and inferred == TI_FLOAT)
        if use_native then
            cg.emit(type_str .. " " .. b.cname .. " = " .. ctrl .. ";")
        else
            cg.emit("CVar " .. b.cname .. " = " .. type_infer.box_native(ctrl, loop_type) .. ";")
        end
    end
    cg.emit("{")
    cg.loop_stack[#cg.loop_stack + 1] = { cont = nil }
    cg.gen_block(stmt.block)
    cg.loop_stack[#cg.loop_stack] = nil
    cg.emit("}")
    cg.emit("}")
    if float_end_to_int then cg.emit("}") end
    return true
end

-- Table spec helpers for codegen
function lookup_var_spec(cg, obj_node)
    local cur = obj_node
    while cur ~= nil and cur.tag == "paren" do cur = cur.e end
    if cur ~= nil and cur.tag == "ident" then
        return cg.ir.var_spec_annotations[cur]
    end
    return nil
end

function emit_table_spec_write(cg, spec_name, obj_frag, desc, key_info, val_frag)
    local meta = cg.ir.spec_type_metadata[spec_name]
    if meta == nil then return false end
    local f = meta.field_by_desc[desc]
    if f == nil then return false end
    local idx = meta.idx_by_desc[desc]
    local tv = cg.new_typed_temp("flua_spec_val")
    cg.emit(tv .. " = " .. val_frag .. ";")
    cg.emit("{ CVar __flsv = (" .. tv .. "); FlCheckConstTable((" .. obj_frag .. "), &fl_spec_hint); (((" .. spec_name .. " *)(" .. obj_frag .. ").data_.t->spec)->" .. f.c_field_name .. ") = __flsv; (" .. obj_frag .. ").data_.t->spec_vals[" .. tostring(idx) .. "] = __flsv; }")
    if key_info.kind == "string" then
        local sid = cg.intern(key_info.key)
        cg.emit(obj_frag .. ".data_.t->spec_keys[" .. tostring(idx) .. "] = (CVar){.type_ = VAR_STRINGID, .data_.i = __fakelua_cache_sid_" .. tostring(sid) .. "};")
    elseif key_info.kind == "int" then
        cg.emit(obj_frag .. ".data_.t->spec_keys[" .. tostring(idx) .. "] = (CVar){.type_ = VAR_INT, .data_.i = " .. format_c_int64(key_info.int_value) .. "};")
    elseif key_info.kind == "float" then
        cg.emit(obj_frag .. ".data_.t->spec_keys[" .. tostring(idx) .. "] = (CVar){.type_ = VAR_FLOAT, .data_.f = " .. format_c_double(key_info.float_value) .. "};")
    elseif key_info.kind == "bool" then
        cg.emit(obj_frag .. ".data_.t->spec_keys[" .. tostring(idx) .. "] = (CVar){.type_ = VAR_BOOL, .data_.b = " .. (key_info.bool_value and "true" or "false") .. "};")
    end
    return true
end

function emit_table_optional_fields(cg, t, spec_info)
    if spec_info == nil or not spec_info.can_specialize then return end
    local sn = spec_info.spec_name
    for i = 1, #spec_info.fields do
        local sf = spec_info.fields[i]
        if sf.optional then
            local idx = i - 1
            cg.emit("{ CVar __flsv = kNil; FlCheckConstTable((" .. t .. "), &fl_spec_hint); (((" .. sn .. " *)(" .. t .. ").data_.t->spec)->" .. sf.c_field_name .. ") = __flsv; (" .. t .. ").data_.t->spec_vals[" .. tostring(idx) .. "] = __flsv; }")
            if sf.key_kind == "string" then
                local sid = cg.intern(sf.key)
                cg.emit(t .. ".data_.t->spec_keys[" .. tostring(idx) .. "] = (CVar){.type_ = VAR_STRINGID, .data_.i = __fakelua_cache_sid_" .. tostring(sid) .. "};")
            elseif sf.key_kind == "int" then
                cg.emit(t .. ".data_.t->spec_keys[" .. tostring(idx) .. "] = (CVar){.type_ = VAR_INT, .data_.i = " .. format_c_int64(sf.int_value) .. "};")
            elseif sf.key_kind == "float" then
                cg.emit(t .. ".data_.t->spec_keys[" .. tostring(idx) .. "] = (CVar){.type_ = VAR_FLOAT, .data_.f = " .. format_c_double(sf.float_value) .. "};")
            elseif sf.key_kind == "bool" then
                cg.emit(t .. ".data_.t->spec_keys[" .. tostring(idx) .. "] = (CVar){.type_ = VAR_BOOL, .data_.b = " .. (sf.bool_value and "true" or "false") .. "};")
            end
        end
    end
end

function emit_local_stmt(cg, stmt, is_chunk)
    local last_exp = stmt.exps[#stmt.exps]
    local last_expand = #stmt.names > #stmt.exps and last_exp ~= nil and (last_exp.tag == "call" or last_exp.tag == "vararg")
    local multi_res = nil
    local multi_idx = 0
    for i = 1, #stmt.names do
        local b = stmt.bindings[i]
        local has_e = (i <= #stmt.exps)
        local is_multi_slot = last_expand and (i >= #stmt.exps)
        if is_chunk then
            if type_infer.is_num(cg.ir.global_const_vars[b]) then
                -- already emitted as static const int64_t / double
            elseif is_multi_slot then
                if multi_res == nil then multi_res = cg.gen_exp(last_exp) end
                cg.emit(b.cname .. " = FlUnboxMulti(" .. multi_res .. ", " .. tostring(multi_idx) .. ");")
                multi_idx = multi_idx + 1
            else
                cg.emit(b.cname .. " = " .. (has_e and cg.gen_single(stmt.exps[i]) or "kNil") .. ";")
            end
        elseif b.boxed then
            local init_v
            if is_multi_slot then
                if multi_res == nil then multi_res = cg.gen_exp(last_exp) end
                init_v = "FlUnboxMulti(" .. multi_res .. ", " .. tostring(multi_idx) .. ")"
                multi_idx = multi_idx + 1
            else
                init_v = has_e and cg.gen_single(stmt.exps[i]) or "kNil"
            end
            cg.emit("CVar * " .. b.boxname .. " = FlAllocUpvalueBox(_S, FlInConstInit());")
            cg.emit("FlStoreUpvalueBox(_S, " .. b.boxname .. ", " .. init_v .. ");")
        else
            local bt = get_binding_type(cg, b)
            if type_infer.is_num(bt) and has_e and not is_multi_slot then
                local ne = try_compile_native_expr(cg, stmt.exps[i])
                if ne ~= nil then
                    cg.emit(type_infer.math_ctype(bt) .. " " .. b.cname .. " = " .. ne .. ";")
                else
                    cg.emit(type_infer.math_ctype(bt) .. " " .. b.cname .. ";")
                    emit_typed_assign(cg, b, bt, stmt.exps[i], nil)
                end
            elseif is_multi_slot then
                if multi_res == nil then multi_res = cg.gen_exp(last_exp) end
                cg.emit("CVar " .. b.cname .. " = FlUnboxMulti(" .. multi_res .. ", " .. tostring(multi_idx) .. ");")
                multi_idx = multi_idx + 1
            else
                cg.emit("CVar " .. b.cname .. " = " .. (has_e and cg.gen_single(stmt.exps[i]) or "kNil") .. ";")
            end
        end
    end
    for i = #stmt.names + 1, #stmt.exps do
        cg.gen_exp(stmt.exps[i])
    end
end

function try_spec_field_read(cg, obj_node, obj_frag, field_name)
    local sp = lookup_var_spec(cg, obj_node)
    if sp == nil then return nil end
    local meta = cg.ir.spec_type_metadata[sp]
    local sf = meta ~= nil and meta.field_by_desc["S_" .. field_name] or nil
    if sf == nil then return nil end
    return "(((" .. sp .. " *)(" .. obj_frag .. ").data_.t->spec)->" .. sf.c_field_name .. ")"
end

function try_spec_index_read(cg, obj_node, obj_frag, key_node)
    local sp = lookup_var_spec(cg, obj_node)
    local lk = table_spec.classify_literal_key(key_node)
    if sp ~= nil and lk ~= nil then
        local meta = cg.ir.spec_type_metadata[sp]
        local sf = meta ~= nil and meta.field_by_desc[lk.desc] or nil
        if sf ~= nil then
            return "(((" .. sp .. " *)(" .. obj_frag .. ").data_.t->spec)->" .. sf.c_field_name .. ")", lk
        end
    end
    return nil, lk
end

function emit_native_return(cg, e, is_exp, emit_return)
    local ne = try_compile_native_expr(cg, e)
    local rt = cg.spec_ctx.ret_type
    if ne ~= nil then
        emit_return(ne, type_infer.ret_ctype(rt))
        return
    end
    local cv = is_exp and cg.gen_exp(e) or cg.gen_single(e)
    local tmp = cg.new_typed_temp("flua_ret_tmp")
    cg.emit(tmp .. " = " .. cv .. ";")
    if rt == "INT" then
        emit_return("((" .. tmp .. ").type_ == VAR_INT ? (" .. tmp .. ").data_.i : (int64_t)(" .. tmp .. ").data_.f)", "int64_t")
    else
        emit_return("((" .. tmp .. ").type_ == VAR_FLOAT ? (" .. tmp .. ").data_.f : (double)(" .. tmp .. ").data_.i)", "double")
    end
end
