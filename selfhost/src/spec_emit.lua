-- 表结构特化（flua_spec_*）C 代码发射。

package "spec_emit"

-- Emit one Spec typedef + get/set (string keys only fast path kept small; int/bool/float included)
local function ti_c_int_literal(v)
    if v == nil then return "0" end
    if v <= -2147483648 or v >= 2147483648 then
        if v == math.mininteger then return "(-9223372036854775807LL - 1LL)" end
        return tostring(v) .. "LL"
    end
    return tostring(v)
end

local function ti_c_double_literal(f)
    local d = f.float_value
    if d == nil then d = tonumber(f.key) end
    if d ~= d then return "((float)(0.0 / 0.0))" end
    if d == math.huge then return "(1.0 / 0.0)" end
    if d == -math.huge then return "(-(1.0 / 0.0))" end
    local t = string.format("%.17g", d)
    if string.find(t, ".", 1, true) == nil and string.find(t, "e", 1, true) == nil and string.find(t, "E", 1, true) == nil then
        t = t .. ".0"
    end
    return t
end

-- 表结构 spec 的 get/set 访问器：与种子 CGen::EmitSpecAccessor 同构
-- （字符串键 STRINGID/STRING、整数键含 float 形式访问、浮点键含 int 形式访问、布尔键）。
local function emit_spec_accessor(sn, meta, puts, intern, c_escape, is_get)
    puts("    " .. sn .. " *s = (" .. sn .. " *)tbl->spec;")
    if meta.has_string_keys then
        puts("    if (__builtin_expect(!!(k.type_ == VAR_STRINGID), 1)) {")
        for i = 1, #meta.fields do
            local f = meta.fields[i]
            if f.key_kind == "string" then
                local sid = intern(f.key)
                local idx = i - 1
                if is_get then
                    puts("            if (k.data_.i == __fakelua_cache_sid_" .. tostring(sid) .. ") { *__finish = true; return s->" .. f.c_field_name .. "; }")
                else
                    puts("            if (k.data_.i == __fakelua_cache_sid_" .. tostring(sid) .. ") { s->" .. f.c_field_name .. " = v; tbl->spec_vals[" .. tostring(idx) .. "] = v; tbl->spec_keys[" .. tostring(idx) .. "] = k; *__finish = true; return; }")
end
            end
        end
        puts("    } else if (k.type_ == VAR_STRING) {")
        puts("        VarString *__vs = k.data_.s;")
        for i = 1, #meta.fields do
            local f = meta.fields[i]
            if f.key_kind == "string" then
                local sid = intern(f.key)
                local idx = i - 1
                local cond = "if (__vs->size_ == " .. tostring(#f.key) .. " && memcmp(__vs->data_, " .. c_escape(f.key) .. ", " .. tostring(#f.key) .. ") == 0)"
                if is_get then
                    puts("        " .. cond .. " { *__finish = true; return s->" .. f.c_field_name .. "; }")
                else
                    puts("        " .. cond .. " { s->" .. f.c_field_name .. " = v; tbl->spec_vals[" .. tostring(idx) .. "] = v; tbl->spec_keys[" .. tostring(idx) .. "] = (CVar){.type_ = VAR_STRINGID, .data_.i = __fakelua_cache_sid_" .. tostring(sid) .. "}; *__finish = true; return; }")
end
            end
        end
        puts("    }")
    end
    if meta.has_int_keys then
        puts("    if (k.type_ == VAR_INT) {")
        puts("        switch (k.data_.i) {")
        for i = 1, #meta.fields do
            local f = meta.fields[i]
            if f.key_kind == "int" then
                local idx = i - 1
                if is_get then
                    puts("            case " .. ti_c_int_literal(f.int_value) .. ": *__finish = true; return s->" .. f.c_field_name .. ";")
                else
                    puts("            case " .. ti_c_int_literal(f.int_value) .. ": s->" .. f.c_field_name .. " = v; tbl->spec_vals[" .. tostring(idx) .. "] = v; tbl->spec_keys[" .. tostring(idx) .. "] = k; *__finish = true; return;")
end
            end
        end
        puts("            default: break;")
        puts("        }")
        puts("    } else if (k.type_ == VAR_FLOAT) {")
        puts("        double __fval = k.data_.f;")
        for i = 1, #meta.fields do
            local f = meta.fields[i]
            if f.key_kind == "int" then
                local idx = i - 1
                if is_get then
                    puts("        if (FlIntFloatEqual(" .. ti_c_int_literal(f.int_value) .. ", __fval)) { *__finish = true; return s->" .. f.c_field_name .. "; }")
                else
                    puts("        if (FlIntFloatEqual(" .. ti_c_int_literal(f.int_value) .. ", __fval)) { s->" .. f.c_field_name .. " = v; tbl->spec_vals[" .. tostring(idx) .. "] = v; tbl->spec_keys[" .. tostring(idx) .. "] = k; *__finish = true; return; }")
end
            end
        end
        puts("    }")
    end
    if meta.has_float_keys then
        puts("    if (k.type_ == VAR_FLOAT) {")
        puts("        double __fval = k.data_.f;")
        for i = 1, #meta.fields do
            local f = meta.fields[i]
            if f.key_kind == "float" then
                local idx = i - 1
                if is_get then
                    puts("        if (__fval == " .. ti_c_double_literal(f) .. ") { *__finish = true; return s->" .. f.c_field_name .. "; }")
                else
                    puts("        if (__fval == " .. ti_c_double_literal(f) .. ") { s->" .. f.c_field_name .. " = v; tbl->spec_vals[" .. tostring(idx) .. "] = v; tbl->spec_keys[" .. tostring(idx) .. "] = k; *__finish = true; return; }")
end
            end
        end
        puts("    } else if (k.type_ == VAR_INT) {")
        puts("        int64_t __ival = k.data_.i;")
        for i = 1, #meta.fields do
            local f = meta.fields[i]
            if f.key_kind == "float" then
                local idx = i - 1
                if is_get then
                    puts("        if (FlIntFloatEqual(__ival, " .. ti_c_double_literal(f) .. ")) { *__finish = true; return s->" .. f.c_field_name .. "; }")
                else
                    puts("        if (FlIntFloatEqual(__ival, " .. ti_c_double_literal(f) .. ")) { s->" .. f.c_field_name .. " = v; tbl->spec_vals[" .. tostring(idx) .. "] = v; tbl->spec_keys[" .. tostring(idx) .. "] = k; *__finish = true; return; }")
end
            end
        end
        puts("    }")
    end
    if meta.has_bool_keys then
        puts("    if (k.type_ == VAR_BOOL) {")
        puts("        bool __bval = k.data_.b;")
        for i = 1, #meta.fields do
            local f = meta.fields[i]
            if f.key_kind == "bool" then
                local idx = i - 1
                if is_get then
                    puts("        if (__bval == " .. (f.bool_value and "true" or "false") .. ") { *__finish = true; return s->" .. f.c_field_name .. "; }")
                else
                    puts("        if (__bval == " .. (f.bool_value and "true" or "false") .. ") { s->" .. f.c_field_name .. " = v; tbl->spec_vals[" .. tostring(idx) .. "] = v; tbl->spec_keys[" .. tostring(idx) .. "] = k; *__finish = true; return; }")
end
            end
        end
        puts("    }")
    end
end

local function emit_one_spec_type(sn, meta, puts, intern, c_escape)
    puts("typedef struct " .. sn .. " {")
    for i = 1, #meta.fields do puts("    CVar " .. meta.fields[i].c_field_name .. ";") end
    puts("} " .. sn .. ";")
    puts("static CVar FlGetTableStrId_" .. sn .. "(VarTable *tbl, CVar k, bool *__finish) {")
    emit_spec_accessor(sn, meta, puts, intern, c_escape, true)
    puts("    *__finish = false;")
    puts("    return (CVar){VAR_NIL};")
    puts("}")
    puts("static void FlSetTableStrId_" .. sn .. "(VarTable *tbl, CVar k, CVar v, bool *__finish) {")
    emit_spec_accessor(sn, meta, puts, intern, c_escape, false)
    puts("    *__finish = false;")
    puts("}")
end

function emit_table_spec_types(ir, puts, intern, c_escape)
    local names = {}
    for name, _ in pairs(ir.spec_type_metadata) do names[#names + 1] = name end
    table.sort(names)
    for _, sn in ipairs(names) do
        emit_one_spec_type(sn, ir.spec_type_metadata[sn], puts, intern, c_escape)
    end
end
