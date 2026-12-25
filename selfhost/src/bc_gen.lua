-- 纯 Lua 字节码生成器（JIT_INTERP 后端）：
-- 将 lexer -> parser -> semantic 产出的 AST 与作用域信息直接编译为 FakeLua VM 字节码（FLBC0001），
-- 经 flua_rt.load_bc 加载进解释器执行，不回退调用任何 C++ 编译器前端。

package "bc_gen"

local OP_MOVE      = 0
local OP_LOADK     = 1
local OP_LOADNIL   = 2
local OP_LOADBOOL  = 3
local OP_GETGLOBAL = 4
local OP_SETGLOBAL = 5
local OP_GETUPVAL  = 6
local OP_SETUPVAL  = 7
local OP_GETTABLE  = 8
local OP_SETTABLE  = 9
local OP_NEWTABLE  = 10
local OP_NEWBOX    = 11
local OP_ADD       = 12
local OP_SUB       = 13
local OP_MUL       = 14
local OP_DIV       = 15
local OP_IDIV      = 16
local OP_MOD       = 17
local OP_POW       = 18
local OP_BAND      = 19
local OP_BXOR      = 20
local OP_BOR       = 21
local OP_SHL       = 22
local OP_SHR       = 23
local OP_CONCAT    = 24
local OP_UNM       = 25
local OP_NOT       = 26
local OP_LEN       = 27
local OP_BNOT      = 28
local OP_EQ        = 29
local OP_LT        = 30
local OP_LE        = 31
local OP_TESTJMP   = 32
local OP_JMP       = 33
local OP_CALL      = 34
local OP_CALLNAME  = 35
local OP_TAIL      = 36
local OP_TAILNAME  = 37
local OP_RETURN    = 38
local OP_CLOSURE   = 39
local OP_SETLIST   = 40
local OP_TABENT    = 41
local OP_TABCOUNT  = 42
local OP_UNBOX     = 43
local OP_MAKEMULTI = 44
local OP_COMBINE   = 45
local OP_THROW     = 46
local OP_FORPREP   = 47
local OP_FORLOOP   = 48
local OP_STRMETHOD = 49

local BINOP_MAP = {
    ["+"]  = OP_ADD,
    ["-"]  = OP_SUB,
    ["*"]  = OP_MUL,
    ["/"]  = OP_DIV,
    ["//"] = OP_IDIV,
    ["%"]  = OP_MOD,
    ["^"]  = OP_POW,
    ["&"]  = OP_BAND,
    ["~"]  = OP_BXOR,
    ["|"]  = OP_BOR,
    ["<<"] = OP_SHL,
    [">>"] = OP_SHR,
    [".."] = OP_CONCAT,
}

-- ── 二进制编码工具（小端序 FLBC0001） ──

local function pack_u8(v)
    return string.char(v & 255)
end

local function pack_u16(v)
    return string.char(v & 255, (v >> 8) & 255)
end

local function pack_u32(v)
    return string.char(v & 255, (v >> 8) & 255, (v >> 16) & 255, (v >> 24) & 255)
end

local function pack_i64(v)
    return string.char(
        v & 255,
        (v >> 8) & 255,
        (v >> 16) & 255,
        (v >> 24) & 255,
        (v >> 32) & 255,
        (v >> 40) & 255,
        (v >> 48) & 255,
        (v >> 56) & 255
    )
end

local function pack_str(s)
    return pack_u32(#s) .. s
end

local function hex_val(b)
    if b >= 48 and b <= 57 then
        return b - 48
    elseif b >= 65 and b <= 70 then
        return b - 55
    elseif b >= 97 and b <= 102 then
        return b - 87
    end
    return -1
end

local function parse_number_const(text)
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
        return 2, v
    end
    local f = tonumber(text)
    if f == nil then
        f = 0.0
    end
    return 3, f
end

local function format_float_str(v)
    if v ~= v then
        return "nan"
    elseif v == math.huge then
        return "inf"
    elseif v == -math.huge then
        return "-inf"
    end
    return string.format("%.17g", v)
end

local function is_expandable(node)
    return node ~= nil and (node.tag == "call" or node.tag == "vararg")
end

local function native_chain_name(node)
    if node == nil then
        return nil
    end
    if node.tag == "ident" then
        if node.ref ~= nil and (node.ref.kind == "native" or node.ref.kind == "nativeroot" or node.ref.kind == "dynamic") then
            return node.ref.name
        end
        return nil
    elseif node.tag == "field" then
        local base = native_chain_name(node.obj)
        if base ~= nil then
            return base .. "." .. node.name
        end
    end
    return nil
end

local function native_const_value(chain)
    if chain == "math.pi" then
        return 3, 3.14159265358979323846
    elseif chain == "math.huge" then
        return 3, math.huge
    elseif chain == "math.maxinteger" then
        return 2, math.maxinteger
    elseif chain == "math.mininteger" then
        return 2, math.mininteger
    elseif chain == "string.charpattern" then
        return 4, string.char(91, 0, 45, 255, 93)
    elseif chain == "utf8.charpattern" then
        return 4, string.char(91, 0, 45, 127, 194, 45, 244, 93, 91, 128, 45, 191, 93, 42)
    end
    return nil, nil
end

-- ── Proto 构造与指令发射 ──

local function new_proto(unit, name, param_count, is_vararg)
    local idx = #unit.protos
    local p = {
        idx = idx,
        name = name,
        param_count = param_count,
        is_vararg = is_vararg,
        max_stack = param_count,
        uses_boxes = false,
        consts = {},
        str_const_map = {},
        upvalues = {},
        child_protos = {},
        code = {},
        lines = {},
    }
    unit.protos[idx + 1] = p
    return p
end

local function new_compiler(unit, proto, funcnode, is_chunk, version_str)
    return {
        unit = unit,
        proto = proto,
        funcnode = funcnode,
        is_chunk = is_chunk,
        version_str = version_str,
        stack_top = proto.param_count,
        local_top = proto.param_count,
        cur_line = 0,
        reg_of = {},
        loops = {},
        labels = {},
        pending_gotos = {},
    }
end

local function alloc_reg(fs)
    if fs.stack_top < fs.local_top then
        fs.stack_top = fs.local_top
    end
    local r = fs.stack_top
    fs.stack_top = r + 1
    if r > 255 then
        error("function uses too many registers")
    end
    if fs.stack_top > fs.proto.max_stack then
        fs.proto.max_stack = fs.stack_top
    end
    return r
end

local function alloc_local(fs)
    if fs.local_top < fs.stack_top then
        fs.local_top = fs.stack_top
    end
    local r = fs.local_top
    fs.local_top = r + 1
    fs.stack_top = fs.local_top
    if r > 255 then
        error("function uses too many registers")
    end
    if fs.stack_top > fs.proto.max_stack then
        fs.proto.max_stack = fs.stack_top
    end
    return r
end

local function free_to(fs, top)
    if top < fs.local_top then
        top = fs.local_top
    end
    fs.stack_top = top
end

local function code_size(fs)
    return #fs.proto.code
end

local function emit(fs, op, a, b, c, sbx)
    if op == OP_NEWBOX then
        fs.proto.uses_boxes = true
    end
    local n = #fs.proto.code + 1
    fs.proto.code[n] = {
        op = op,
        a = a or 0,
        b = b or 0,
        c = c or 0,
        sbx = sbx or 0,
    }
    fs.proto.lines[n] = fs.cur_line
    return n - 1
end

local function patch_sbx(fs, ip, target)
    fs.proto.code[ip + 1].sbx = target - ip - 1
end

local function add_const(fs, tag, val)
    local p = fs.proto
    if tag == 4 then
        local existing = p.str_const_map[val]
        if existing ~= nil then
            return existing
        end
        local idx = #p.consts
        p.consts[idx + 1] = { tag = 4, val = val }
        p.str_const_map[val] = idx
        return idx
    end
    local idx = #p.consts
    p.consts[idx + 1] = { tag = tag, val = val }
    return idx
end

local function add_str_pair_consts(fs, s1, s2)
    -- STRMETHOD 要求 K(Bx)=method, K(Bx+1)="string."..method 紧邻存放，不复用 map。
    local p = fs.proto
    local idx = #p.consts
    p.consts[idx + 1] = { tag = 4, val = s1 }
    p.consts[idx + 2] = { tag = 4, val = s2 }
    return idx
end

local function add_child_proto(fs, child_proto)
    local ch = fs.proto.child_protos
    local idx = #ch
    ch[idx + 1] = child_proto.idx
    return idx
end

-- 相互递归的编译函数采用文件级 function（FakeLua 文件级函数天然支持相互递归，且无闭包装箱开销）。

local function emit_closure(fs, fnode)
    local child = fs.unit.proto_of[fnode]
    if child == nil then
        child = compile_function(fs.unit, fnode, fs.version_str)
    end
    local uvs = {}
    if fnode.info ~= nil and fnode.info.ctx ~= nil and fnode.info.ctx.upvalues ~= nil then
        local src_uvs = fnode.info.ctx.upvalues
        for i = 1, #src_uvs do
            local e = src_uvs[i]
            if e.from_kind == "local" then
                local reg = fs.reg_of[e.binding.id]
                if reg == nil then
                    reg = 0
                end
                uvs[i] = { in_stack = true, idx = reg }
                fs.proto.uses_boxes = true
            else
                uvs[i] = { in_stack = false, idx = e.from_index or 0 }
            end
        end
    end
    child.upvalues = uvs
    local cidx = add_child_proto(fs, child)
    local r = alloc_reg(fs)
    emit(fs, OP_CLOSURE, r, 0, 0, cidx)
    return r
end

local function emit_load_ident(fs, node)
    local ref = node.ref
    if ref == nil then
        local r = alloc_reg(fs)
        emit(fs, OP_LOADNIL, r, 0, 0, 0)
        return r
    end
    if ref.kind == "local" then
        local reg = fs.reg_of[ref.binding.id]
        local r = alloc_reg(fs)
        emit(fs, OP_MOVE, r, reg, 0, 0)
        return r
    elseif ref.kind == "upvalue" then
        local r = alloc_reg(fs)
        emit(fs, OP_GETUPVAL, r, ref.index, 0, 0)
        return r
    elseif ref.kind == "filelocal" then
        local r = alloc_reg(fs)
        emit(fs, OP_GETGLOBAL, r, 0, 0, add_const(fs, 4, ref.binding.name))
        return r
    elseif ref.kind == "filefunc" then
        local fp = fs.unit.proto_of[ref.func]
        local cidx = add_child_proto(fs, fp)
        local r = alloc_reg(fs)
        emit(fs, OP_CLOSURE, r, 0, 0, cidx)
        return r
    elseif ref.kind == "version" then
        local r = alloc_reg(fs)
        emit(fs, OP_LOADK, r, 0, 0, add_const(fs, 4, "Fakelua " .. fs.version_str))
        return r
    elseif ref.kind == "vararg" then
        local reg = fs.reg_of[fs.funcnode.info.ctx.vararg_binding.id]
        local r = alloc_reg(fs)
        emit(fs, OP_MOVE, r, reg, 0, 0)
        return r
    end
    local r = alloc_reg(fs)
    emit(fs, OP_GETGLOBAL, r, 0, 0, add_const(fs, 4, node.name))
    return r
end

local function emit_store_ident(fs, node, src_reg)
    local ref = node.ref
    if ref == nil then
        emit(fs, OP_SETGLOBAL, src_reg, 0, 0, add_const(fs, 4, node.name))
        return
    end
    if ref.kind == "local" then
        local dst = fs.reg_of[ref.binding.id]
        if dst ~= src_reg then
            emit(fs, OP_MOVE, dst, src_reg, 0, 0)
        end
    elseif ref.kind == "upvalue" then
        emit(fs, OP_SETUPVAL, src_reg, ref.index, 0, 0)
    elseif ref.kind == "filelocal" then
        emit(fs, OP_SETGLOBAL, src_reg, 0, 0, add_const(fs, 4, ref.binding.name))
    else
        emit(fs, OP_SETGLOBAL, src_reg, 0, 0, add_const(fs, 4, node.name))
    end
end

local function emit_store_target(fs, target, src_reg)
    if target.tag == "ident" then
        emit_store_ident(fs, target, src_reg)
    elseif target.tag == "field" then
        local saved = fs.stack_top
        local obj = compile_single(fs, target.obj)
        local key = alloc_reg(fs)
        emit(fs, OP_LOADK, key, 0, 0, add_const(fs, 4, target.name))
        emit(fs, OP_SETTABLE, obj, key, src_reg, 0)
        free_to(fs, saved)
    elseif target.tag == "index" then
        local saved = fs.stack_top
        local obj = compile_single(fs, target.obj)
        local key = compile_single(fs, target.key)
        emit(fs, OP_SETTABLE, obj, key, src_reg, 0)
        free_to(fs, saved)
    end
end

local function eval_values_to_regs(fs, exps, want)
    local regs = {}
    local n = #exps
    local last_expand = n > 0 and is_expandable(exps[n])
    local i = 1
    while i <= want do
        if i <= n then
            if i == n and last_expand and i < want then
                local mreg = compile_exp(fs, exps[n], true)
                local j = 0
                while i + j <= want do
                    local r = alloc_reg(fs)
                    emit(fs, OP_UNBOX, r, mreg, j, 0)
                    regs[i + j] = r
                    j = j + 1
                end
                break
            else
                regs[i] = compile_single(fs, exps[i])
            end
        else
            local r = alloc_reg(fs)
            emit(fs, OP_LOADNIL, r, 0, 0, 0)
            regs[i] = r
        end
        i = i + 1
    end
    for k = want + 1, n do
        local saved = fs.stack_top
        compile_exp(fs, exps[k], false)
        free_to(fs, saved)
    end
    return regs
end

local function emit_call_args_contiguous(fs, base_reg, args, first_slot_offset)
    -- 将实参依次放入 base_reg + first_slot_offset .. 连续寄存器中。
    -- 先在栈顶以上逐个求值再搬运，确保临时寄存器不覆盖已求值的实参槽。
    local nargs = #args
    local tmp_regs = {}
    for i = 1, nargs do
        local is_last = (i == nargs)
        local preserve = is_last and is_expandable(args[i])
        tmp_regs[i] = compile_exp(fs, args[i], preserve)
    end
    for i = 1, nargs do
        local dst = base_reg + first_slot_offset + i - 1
        if tmp_regs[i] ~= dst then
            emit(fs, OP_MOVE, dst, tmp_regs[i], 0, 0)
        end
    end
    return nargs
end

function compile_call(fs, node, preserve_multi, is_tail)
    local prev_line = fs.cur_line
    if node.line ~= nil then
        fs.cur_line = node.line
    end
    local unbox = preserve_multi and 0 or 1
    local nargs = #node.args

    -- 0. 编译期内置宏 FAKELUA_SET_TABLE(t, k, v) -> OP_SETTABLE
    if node.method == nil and node.func.tag == "ident" and node.func.name == "FAKELUA_SET_TABLE" then
        local tr = compile_single(fs, node.args[1])
        local kr = compile_single(fs, node.args[2])
        local vr = compile_single(fs, node.args[3])
        emit(fs, OP_SETTABLE, tr, kr, vr, 0)
        local res = alloc_reg(fs)
        emit(fs, OP_LOADNIL, res, 1, 0, 0)
        fs.cur_line = prev_line
        return res
    end

    -- 1. 方法调用 obj:method(args...) -> STRMETHOD（表则查表调闭包，非表则调 string.<method>）
    if node.method ~= nil then
        local base = alloc_reg(fs)
        for i = 1, nargs do
            alloc_reg(fs)
        end
        local self_r = compile_single(fs, node.func)
        if self_r ~= base then
            emit(fs, OP_MOVE, base, self_r, 0, 0)
        end
        emit_call_args_contiguous(fs, base, node.args, 1)
        local kidx = add_str_pair_consts(fs, node.method, "string." .. node.method)
        local flags = is_tail and 2 or unbox
        emit(fs, OP_STRMETHOD, base, nargs + 1, flags, kidx)
        free_to(fs, base + 1)
        fs.cur_line = prev_line
        return base
    end

    -- 2. 命名函数调用（文件级函数、跨 package 函数或 native 函数）
    local named = nil
    if node.func.tag == "ident" and node.func.ref ~= nil then
        if node.func.ref.kind == "filefunc" then
            named = node.func.ref.func.lua_qualified or node.func.ref.func.lua_bare
        elseif node.func.ref.kind == "native" or node.func.ref.kind == "dynamic" then
            named = node.func.ref.name
        end
    elseif node.func.tag == "field" then
        named = native_chain_name(node.func)
        -- io.stderr.write(...)：io.stderr 是标准流文件对象，整条链按方法调用生成
        if named ~= nil and (string.match(named, "^io%.stdin%.") or string.match(named, "^io%.stdout%.")
            or string.match(named, "^io%.stderr%.")) then
            named = nil
        end
    end

    if named ~= nil then
        local base = alloc_reg(fs)
        for i = 2, nargs do
            alloc_reg(fs)
        end
        if nargs > 0 then
            emit_call_args_contiguous(fs, base, node.args, 0)
        end
        local kidx = add_const(fs, 4, named)
        if is_tail then
            emit(fs, OP_TAILNAME, base, nargs, 0, kidx)
        else
            emit(fs, OP_CALLNAME, base, nargs, unbox, kidx)
        end
        free_to(fs, base + 1)
        fs.cur_line = prev_line
        return base
    end

    -- 3. 通用闭包调用 R(base)(R(base+1)..)
    local base = alloc_reg(fs)
    for i = 1, nargs do
        alloc_reg(fs)
    end
    local fn_r = compile_single(fs, node.func)
    if fn_r ~= base then
        emit(fs, OP_MOVE, base, fn_r, 0, 0)
    end
    if nargs > 0 then
        emit_call_args_contiguous(fs, base, node.args, 1)
    end
    if is_tail then
        emit(fs, OP_TAIL, base, nargs, 0, 0)
    else
        emit(fs, OP_CALL, base, nargs, unbox, 0)
    end
    free_to(fs, base + 1)
    fs.cur_line = prev_line
    return base
end

local function compile_table_ctor(fs, node)
    local tbl = alloc_reg(fs)
    emit(fs, OP_NEWTABLE, tbl, 0, 0, 0)
    local posi = 0
    local nfields = #node.fields
    for i = 1, nfields do
        local f = node.fields[i]
        local saved = fs.stack_top
        if f.fieldname ~= nil then
            local k = alloc_reg(fs)
            emit(fs, OP_LOADK, k, 0, 0, add_const(fs, 4, f.fieldname))
            local v = compile_single(fs, f.value)
            emit(fs, OP_SETTABLE, tbl, k, v, 0)
        elseif f.key ~= nil then
            local k = compile_single(fs, f.key)
            local v = compile_single(fs, f.value)
            emit(fs, OP_SETTABLE, tbl, k, v, 0)
        else
            posi = posi + 1
            if i == nfields and is_expandable(f.value) then
                local v = compile_exp(fs, f.value, true)
                emit(fs, OP_SETLIST, tbl, 0, v, posi)
            else
                local k = alloc_reg(fs)
                emit(fs, OP_LOADK, k, 0, 0, add_const(fs, 2, posi))
                local v = compile_single(fs, f.value)
                emit(fs, OP_SETTABLE, tbl, k, v, 0)
            end
        end
        free_to(fs, saved)
    end
    return tbl
end

local function compile_binop(fs, node)
    local op = node.op
    if op == "and" or op == "or" then
        local dst = alloc_reg(fs)
        local l = compile_single(fs, node.l)
        emit(fs, OP_MOVE, dst, l, 0, 0)
        free_to(fs, dst + 1)
        local cond = (op == "and") and 0 or 1
        local jmp = emit(fs, OP_TESTJMP, dst, cond, 0, 0)
        local r = compile_single(fs, node.r)
        emit(fs, OP_MOVE, dst, r, 0, 0)
        free_to(fs, dst + 1)
        patch_sbx(fs, jmp, code_size(fs))
        return dst
    end
    local dst = alloc_reg(fs)
    local saved = fs.stack_top
    local l = compile_single(fs, node.l)
    local r = compile_single(fs, node.r)
    if op == "==" then
        emit(fs, OP_EQ, dst, l, r, 0)
    elseif op == "~=" then
        emit(fs, OP_EQ, dst, l, r, 0)
        emit(fs, OP_NOT, dst, dst, 0, 0)
    elseif op == "<" then
        emit(fs, OP_LT, dst, l, r, 0)
    elseif op == "<=" then
        emit(fs, OP_LE, dst, l, r, 0)
    elseif op == ">" then
        emit(fs, OP_LT, dst, r, l, 0)
    elseif op == ">=" then
        emit(fs, OP_LE, dst, r, l, 0)
    else
        local vop = BINOP_MAP[op]
        if vop == nil then
            error("bc_gen: unknown binop " .. tostring(op))
        end
        emit(fs, vop, dst, l, r, 0)
    end
    free_to(fs, saved)
    return dst
end

function compile_exp(fs, node, preserve_multi)
    local prev_line = fs.cur_line
    if node.line ~= nil then
        fs.cur_line = node.line
    end
    local tag = node.tag
    local res
    if tag == "nil" then
        res = alloc_reg(fs)
        emit(fs, OP_LOADNIL, res, 0, 0, 0)
    elseif tag == "true" then
        res = alloc_reg(fs)
        emit(fs, OP_LOADBOOL, res, 1, 0, 0)
    elseif tag == "false" then
        res = alloc_reg(fs)
        emit(fs, OP_LOADBOOL, res, 0, 0, 0)
    elseif tag == "number" then
        local ctag, cval = parse_number_const(node.text)
        res = alloc_reg(fs)
        emit(fs, OP_LOADK, res, 0, 0, add_const(fs, ctag, cval))
    elseif tag == "string" then
        res = alloc_reg(fs)
        emit(fs, OP_LOADK, res, 0, 0, add_const(fs, 4, parser.decode_string_raw(node.raw)))
    elseif tag == "ident" then
        res = emit_load_ident(fs, node)
    elseif tag == "vararg" then
        if node.ref ~= nil and node.ref.kind == "upvalue" then
            res = alloc_reg(fs)
            emit(fs, OP_GETUPVAL, res, node.ref.index, 0, 0)
        else
            local reg = fs.reg_of[fs.funcnode.info.ctx.vararg_binding.id]
            res = alloc_reg(fs)
            emit(fs, OP_MOVE, res, reg, 0, 0)
        end
        if not preserve_multi then
            emit(fs, OP_UNBOX, res, res, 0, 0)
        end
    elseif tag == "paren" then
        res = compile_single(fs, node.e)
    elseif tag == "field" then
        local chain = native_chain_name(node)
        local ntag, nval = nil, nil
        if chain ~= nil then
            ntag, nval = native_const_value(chain)
        end
        if ntag == nil and (chain == "io.stdin" or chain == "io.stdout" or chain == "io.stderr") then
            -- io 标准流文件对象（Lua 5.4 语义）：运行期调用内部取值函数 io.__std_*
            res = alloc_reg(fs)
            emit(fs, OP_CALLNAME, res, 0, 1, add_const(fs, 4, "io.__std_" .. string.sub(chain, 4)))
        elseif ntag ~= nil then
            res = alloc_reg(fs)
            emit(fs, OP_LOADK, res, 0, 0, add_const(fs, ntag, nval))
        else
            res = alloc_reg(fs)
            local saved = fs.stack_top
            local obj = compile_single(fs, node.obj)
            local key = alloc_reg(fs)
            emit(fs, OP_LOADK, key, 0, 0, add_const(fs, 4, node.name))
            emit(fs, OP_GETTABLE, res, obj, key, 0)
            free_to(fs, saved)
        end
    elseif tag == "index" then
        res = alloc_reg(fs)
        local saved = fs.stack_top
        local obj = compile_single(fs, node.obj)
        local key = compile_single(fs, node.key)
        emit(fs, OP_GETTABLE, res, obj, key, 0)
        free_to(fs, saved)
    elseif tag == "func" then
        res = emit_closure(fs, node)
    elseif tag == "call" then
        res = compile_call(fs, node, preserve_multi, false)
    elseif tag == "table" then
        res = compile_table_ctor(fs, node)
    elseif tag == "binop" then
        res = compile_binop(fs, node)
    elseif tag == "unop" then
        res = alloc_reg(fs)
        local saved = fs.stack_top
        local e = compile_single(fs, node.e)
        if node.op == "-" then
            emit(fs, OP_UNM, res, e, 0, 0)
        elseif node.op == "not" then
            emit(fs, OP_NOT, res, e, 0, 0)
        elseif node.op == "#" then
            emit(fs, OP_LEN, res, e, 0, 0)
        elseif node.op == "~" then
            emit(fs, OP_BNOT, res, e, 0, 0)
        end
        free_to(fs, saved)
    else
        error("bc_gen: unsupported exp tag " .. tostring(tag))
    end
    fs.cur_line = prev_line
    return res
end

function compile_single(fs, node)
    return compile_exp(fs, node, false)
end

-- ── 语句编译 ──

local function compile_stmt_if(fs, stmt)
    local end_jmps = {}
    local nclauses = #stmt.clauses
    for i = 1, nclauses do
        local clause = stmt.clauses[i]
        local saved = fs.stack_top
        local c = compile_single(fs, clause.cond)
        local jmp_false = emit(fs, OP_TESTJMP, c, 0, 0, 0)
        free_to(fs, saved)
        compile_block(fs, clause.block)
        if i < nclauses or stmt.else_block ~= nil then
            end_jmps[#end_jmps + 1] = emit(fs, OP_JMP, 0, 0, 0, 0)
        end
        patch_sbx(fs, jmp_false, code_size(fs))
    end
    if stmt.else_block ~= nil then
        compile_block(fs, stmt.else_block)
    end
    local end_ip = code_size(fs)
    for i = 1, #end_jmps do
        patch_sbx(fs, end_jmps[i], end_ip)
    end
end

local function compile_stmt_while(fs, stmt)
    local head = code_size(fs)
    local saved = fs.stack_top
    local c = compile_single(fs, stmt.cond)
    local jmp_exit = emit(fs, OP_TESTJMP, c, 0, 0, 0)
    free_to(fs, saved)
    local loop = { continue_ip = head, break_jmps = {}, continue_jmps = {} }
    fs.loops[#fs.loops + 1] = loop
    compile_block(fs, stmt.block)
    fs.loops[#fs.loops] = nil
    emit(fs, OP_JMP, 0, 0, 0, head - code_size(fs) - 1)
    local end_ip = code_size(fs)
    patch_sbx(fs, jmp_exit, end_ip)
    for i = 1, #loop.break_jmps do
        patch_sbx(fs, loop.break_jmps[i], end_ip)
    end
end

local function compile_stmt_repeat(fs, stmt)
    local head = code_size(fs)
    local loop = { continue_ip = -1, break_jmps = {}, continue_jmps = {} }
    fs.loops[#fs.loops + 1] = loop
    for i = 1, #stmt.block do
        compile_stmt(fs, stmt.block[i])
    end
    local cont_ip = code_size(fs)
    for i = 1, #loop.continue_jmps do
        patch_sbx(fs, loop.continue_jmps[i], cont_ip)
    end
    local saved = fs.stack_top
    local c = compile_single(fs, stmt.cond)
    emit(fs, OP_TESTJMP, c, 0, 0, head - code_size(fs) - 1)
    free_to(fs, saved)
    fs.loops[#fs.loops] = nil
    local end_ip = code_size(fs)
    for i = 1, #loop.break_jmps do
        patch_sbx(fs, loop.break_jmps[i], end_ip)
    end
end

local function compile_stmt_fornum(fs, stmt)
    local saved_local = fs.local_top
    local saved_stack = fs.stack_top
    -- FORPREP/FORLOOP 要求 4 个连续槽：ctrl, limit, step, loop_var
    local ctrl = alloc_local(fs)
    local lim  = alloc_local(fs)
    local stp  = alloc_local(fs)
    local lvar = alloc_local(fs)
    local b = stmt.binding
    fs.reg_of[b.id] = lvar

    local r_init = compile_single(fs, stmt.init)
    emit(fs, OP_MOVE, ctrl, r_init, 0, 0)
    free_to(fs, fs.local_top)
    local r_lim = compile_single(fs, stmt.limit)
    emit(fs, OP_MOVE, lim, r_lim, 0, 0)
    free_to(fs, fs.local_top)
    if stmt.step ~= nil then
        local r_stp = compile_single(fs, stmt.step)
        emit(fs, OP_MOVE, stp, r_stp, 0, 0)
        free_to(fs, fs.local_top)
    else
        emit(fs, OP_LOADK, stp, 0, 0, add_const(fs, 2, 1))
    end

    local prep = emit(fs, OP_FORPREP, ctrl, 0, 0, 0)
    local body_ip = code_size(fs)
    if b.boxed then
        emit(fs, OP_NEWBOX, lvar, 0, 0, 0)
    end
    local loop = { continue_ip = -1, break_jmps = {}, continue_jmps = {} }
    fs.loops[#fs.loops + 1] = loop
    compile_block(fs, stmt.block)
    fs.loops[#fs.loops] = nil

    local loop_ip = code_size(fs)
    for i = 1, #loop.continue_jmps do
        patch_sbx(fs, loop.continue_jmps[i], loop_ip)
    end
    emit(fs, OP_FORLOOP, ctrl, 0, 0, body_ip - code_size(fs) - 1)
    local end_ip = code_size(fs)
    patch_sbx(fs, prep, end_ip)
    for i = 1, #loop.break_jmps do
        patch_sbx(fs, loop.break_jmps[i], end_ip)
    end
    free_to(fs, fs.local_top)
end

local function bind_forin_vars(fs, bindings, regs, kreg, vreg)
    if bindings[1].boxed then
        emit(fs, OP_NEWBOX, regs[1], 0, 0, 0)
    end
    emit(fs, OP_MOVE, regs[1], kreg, 0, 0)
    if #bindings >= 2 then
        if bindings[2].boxed then
            emit(fs, OP_NEWBOX, regs[2], 0, 0, 0)
        end
        emit(fs, OP_MOVE, regs[2], vreg, 0, 0)
    end
    for i = 3, #bindings do
        if bindings[i].boxed then
            emit(fs, OP_NEWBOX, regs[i], 0, 0, 0)
        end
        emit(fs, OP_LOADNIL, regs[i], 0, 0, 0)
    end
end

local function compile_stmt_forin(fs, stmt)
    local saved_local = fs.local_top
    local saved_stack = fs.stack_top
    local bindings = stmt.bindings
    local vregs = {}
    for i = 1, #bindings do
        local r = alloc_local(fs)
        vregs[i] = r
        fs.reg_of[bindings[i].id] = r
    end

    -- pairs(t) / ipairs(t) 快速路径（对齐 InterpCodegen）
    local fast_kind = nil
    local fast_tbl_exp = nil
    if #stmt.exps == 1 and stmt.exps[1].tag == "call" and stmt.exps[1].method == nil and
        stmt.exps[1].func.tag == "ident" and stmt.exps[1].func.ref ~= nil and
        stmt.exps[1].func.ref.kind == "native" and #stmt.exps[1].args == 1 then
        local nm = stmt.exps[1].func.ref.name
        if nm == "pairs" or nm == "ipairs" then
            fast_kind = nm
            fast_tbl_exp = stmt.exps[1].args[1]
        end
    end

    if fast_kind == "ipairs" then
        local tbl = alloc_local(fs)
        local r_t = compile_single(fs, fast_tbl_exp)
        emit(fs, OP_MOVE, tbl, r_t, 0, 0)
        free_to(fs, fs.local_top)
        local idx = alloc_local(fs)
        emit(fs, OP_LOADK, idx, 0, 0, add_const(fs, 2, 1))
        local head = code_size(fs)
        local vreg = alloc_reg(fs)
        emit(fs, OP_GETTABLE, vreg, tbl, idx, 0)
        local nlit = alloc_reg(fs)
        emit(fs, OP_LOADNIL, nlit, 0, 0, 0)
        local vnil = alloc_reg(fs)
        emit(fs, OP_EQ, vnil, vreg, nlit, 0)
        local jmp_exit = emit(fs, OP_TESTJMP, vnil, 1, 0, 0)
        bind_forin_vars(fs, bindings, vregs, idx, vreg)
        free_to(fs, fs.local_top)
        local loop = { continue_ip = -1, break_jmps = {}, continue_jmps = {} }
        fs.loops[#fs.loops + 1] = loop
        compile_block(fs, stmt.block)
        fs.loops[#fs.loops] = nil
        local cont_ip = code_size(fs)
        for i = 1, #loop.continue_jmps do
            patch_sbx(fs, loop.continue_jmps[i], cont_ip)
        end
        local one = alloc_reg(fs)
        emit(fs, OP_LOADK, one, 0, 0, add_const(fs, 2, 1))
        emit(fs, OP_ADD, idx, idx, one, 0)
        free_to(fs, fs.local_top)
        emit(fs, OP_JMP, 0, 0, 0, head - code_size(fs) - 1)
        local end_ip = code_size(fs)
        patch_sbx(fs, jmp_exit, end_ip)
        for i = 1, #loop.break_jmps do
            patch_sbx(fs, loop.break_jmps[i], end_ip)
        end
        free_to(fs, fs.local_top)
        return
    end

    if fast_kind == "pairs" then
        local tbl = alloc_local(fs)
        local r_t = compile_single(fs, fast_tbl_exp)
        emit(fs, OP_MOVE, tbl, r_t, 0, 0)
        free_to(fs, fs.local_top)
        local sz = alloc_local(fs)
        emit(fs, OP_TABCOUNT, sz, tbl, 0, 0)
        local idx = alloc_local(fs)
        emit(fs, OP_LOADK, idx, 0, 0, add_const(fs, 2, 0))
        local head = code_size(fs)
        local cmp = alloc_reg(fs)
        emit(fs, OP_LT, cmp, idx, sz, 0)
        local jmp_exit = emit(fs, OP_TESTJMP, cmp, 0, 0, 0)
        local kreg = alloc_reg(fs)
        local vreg = alloc_reg(fs)
        emit(fs, OP_TABENT, tbl, kreg, vreg, idx)
        local nlit = alloc_reg(fs)
        emit(fs, OP_LOADNIL, nlit, 0, 0, 0)
        local vnil = alloc_reg(fs)
        emit(fs, OP_EQ, vnil, vreg, nlit, 0)
        local skip_body = emit(fs, OP_TESTJMP, vnil, 1, 0, 0)
        bind_forin_vars(fs, bindings, vregs, kreg, vreg)
        free_to(fs, fs.local_top)
        local loop = { continue_ip = -1, break_jmps = {}, continue_jmps = {} }
        fs.loops[#fs.loops + 1] = loop
        compile_block(fs, stmt.block)
        fs.loops[#fs.loops] = nil
        local cont_ip = code_size(fs)
        for i = 1, #loop.continue_jmps do
            patch_sbx(fs, loop.continue_jmps[i], cont_ip)
        end
        patch_sbx(fs, skip_body, cont_ip)
        local one = alloc_reg(fs)
        emit(fs, OP_LOADK, one, 0, 0, add_const(fs, 2, 1))
        emit(fs, OP_ADD, idx, idx, one, 0)
        free_to(fs, fs.local_top)
        emit(fs, OP_JMP, 0, 0, 0, head - code_size(fs) - 1)
        local end_ip = code_size(fs)
        patch_sbx(fs, jmp_exit, end_ip)
        for i = 1, #loop.break_jmps do
            patch_sbx(fs, loop.break_jmps[i], end_ip)
        end
        free_to(fs, fs.local_top)
        return
    end

    -- 通用泛型 for 迭代器协议：f, s, var = explist
    local f_reg = alloc_local(fs)
    local s_reg = alloc_local(fs)
    local c_reg = alloc_local(fs)
    local init_regs = eval_values_to_regs(fs, stmt.exps, 3)
    emit(fs, OP_MOVE, f_reg, init_regs[1], 0, 0)
    emit(fs, OP_MOVE, s_reg, init_regs[2], 0, 0)
    emit(fs, OP_MOVE, c_reg, init_regs[3], 0, 0)
    free_to(fs, fs.local_top)

    local head = code_size(fs)
    local base = alloc_reg(fs)
    alloc_reg(fs)
    alloc_reg(fs)
    emit(fs, OP_MOVE, base, f_reg, 0, 0)
    emit(fs, OP_MOVE, base + 1, s_reg, 0, 0)
    emit(fs, OP_MOVE, base + 2, c_reg, 0, 0)
    emit(fs, OP_CALL, base, 2, 0, 0)
    local first = alloc_reg(fs)
    emit(fs, OP_UNBOX, first, base, 0, 0)
    local nlit = alloc_reg(fs)
    emit(fs, OP_LOADNIL, nlit, 0, 0, 0)
    local is_nil = alloc_reg(fs)
    emit(fs, OP_EQ, is_nil, first, nlit, 0)
    local jmp_exit = emit(fs, OP_TESTJMP, is_nil, 1, 0, 0)
    emit(fs, OP_MOVE, c_reg, first, 0, 0)
    for i = 1, #bindings do
        if bindings[i].boxed then
            emit(fs, OP_NEWBOX, vregs[i], 0, 0, 0)
        end
        if i == 1 then
            emit(fs, OP_MOVE, vregs[i], first, 0, 0)
        else
            emit(fs, OP_UNBOX, vregs[i], base, i - 1, 0)
        end
    end
    free_to(fs, fs.local_top)

    local loop = { continue_ip = head, break_jmps = {}, continue_jmps = {} }
    fs.loops[#fs.loops + 1] = loop
    compile_block(fs, stmt.block)
    fs.loops[#fs.loops] = nil
    emit(fs, OP_JMP, 0, 0, 0, head - code_size(fs) - 1)
    local end_ip = code_size(fs)
    patch_sbx(fs, jmp_exit, end_ip)
    for i = 1, #loop.break_jmps do
        patch_sbx(fs, loop.break_jmps[i], end_ip)
    end
    free_to(fs, fs.local_top)
end

local function compile_stmt_return(fs, stmt)
    local exps = stmt.exps
    local n = #exps
    if n == 0 then
        local r = alloc_reg(fs)
        emit(fs, OP_LOADNIL, r, 0, 0, 0)
        emit(fs, OP_RETURN, r, 1, 0, 0)
        return
    end
    if n == 1 then
        local e = exps[1]
        if e.tag == "call" then
            local r = compile_call(fs, e, true, true)
            emit(fs, OP_RETURN, r, 0, 0, 0)
            return
        elseif e.tag == "vararg" then
            local r = compile_exp(fs, e, true)
            emit(fs, OP_RETURN, r, 0, 0, 0)
            return
        elseif e.tag == "ident" and e.ref ~= nil and e.ref.kind == "local" then
            emit(fs, OP_RETURN, fs.reg_of[e.ref.binding.id], 1, 0, 0)
            return
        else
            local r = compile_single(fs, e)
            emit(fs, OP_RETURN, r, 1, 0, 0)
            return
        end
    end
    local last_expand = is_expandable(exps[n])
    local base = alloc_reg(fs)
    for i = 2, n do
        alloc_reg(fs)
    end
    local tmp = {}
    for i = 1, n do
        local is_last = (i == n)
        tmp[i] = compile_exp(fs, exps[i], is_last and last_expand)
    end
    for i = 1, n do
        if tmp[i] ~= base + i - 1 then
            emit(fs, OP_MOVE, base + i - 1, tmp[i], 0, 0)
        end
    end
    if last_expand then
        emit(fs, OP_COMBINE, base, n - 1, 0, 0)
    else
        emit(fs, OP_MAKEMULTI, base, n, 0, 0)
    end
    emit(fs, OP_RETURN, base, 0, 0, 0)
end

function compile_stmt(fs, stmt)
    local prev_line = fs.cur_line
    if stmt.line ~= nil then
        fs.cur_line = stmt.line
    end
    local tag = stmt.tag
    if tag == "local" then
        if fs.is_chunk then
            local vals = eval_values_to_regs(fs, stmt.exps, #stmt.names)
            for i = 1, #stmt.names do
                local b = stmt.bindings[i]
                emit(fs, OP_SETGLOBAL, vals[i], 0, 0, add_const(fs, 4, b.name))
            end
            free_to(fs, fs.local_top)
        elseif #stmt.names == 1 and #stmt.exps == 0 then
            local b = stmt.bindings[1]
            local r = alloc_local(fs)
            fs.reg_of[b.id] = r
            emit(fs, OP_LOADNIL, r, 0, 0, 0)
            if b.boxed then
                emit(fs, OP_NEWBOX, r, 0, 0, 0)
            end
        elseif #stmt.names == 1 and #stmt.exps == 1 and stmt.exps[1].tag == "number" then
            local b = stmt.bindings[1]
            local r = alloc_local(fs)
            fs.reg_of[b.id] = r
            local ctag, cval = parse_number_const(stmt.exps[1].text)
            emit(fs, OP_LOADK, r, 0, 0, add_const(fs, ctag, cval))
            if b.boxed then
                emit(fs, OP_NEWBOX, r, 0, 0, 0)
            end
        elseif #stmt.names == 1 and #stmt.exps == 1 and stmt.exps[1].tag == "string" then
            local b = stmt.bindings[1]
            local r = alloc_local(fs)
            fs.reg_of[b.id] = r
            emit(fs, OP_LOADK, r, 0, 0, add_const(fs, 4, parser.decode_string_raw(stmt.exps[1].raw)))
            if b.boxed then
                emit(fs, OP_NEWBOX, r, 0, 0, 0)
            end
        else
            local lregs = {}
            for i = 1, #stmt.names do
                local r = alloc_local(fs)
                lregs[i] = r
                fs.reg_of[stmt.bindings[i].id] = r
            end
            local vals = eval_values_to_regs(fs, stmt.exps, #stmt.names)
            for i = 1, #stmt.names do
                local b = stmt.bindings[i]
                local r = lregs[i]
                if b.boxed then
                    emit(fs, OP_NEWBOX, r, 0, 0, 0)
                end
                if r ~= vals[i] then
                    emit(fs, OP_MOVE, r, vals[i], 0, 0)
                end
            end
            free_to(fs, fs.local_top)
        end
    elseif tag == "localfunc" then
        local b = stmt.binding
        if fs.is_chunk then
            local cl = emit_closure(fs, stmt.func)
            emit(fs, OP_SETGLOBAL, cl, 0, 0, add_const(fs, 4, b.name))
            free_to(fs, fs.local_top)
        else
            -- 先占槽并建 box，使递归闭包能捕获自身局部槽
            local r = alloc_local(fs)
            fs.reg_of[b.id] = r
            if b.boxed then
                emit(fs, OP_NEWBOX, r, 0, 0, 0)
            end
            local cl = emit_closure(fs, stmt.func)
            emit(fs, OP_MOVE, r, cl, 0, 0)
            free_to(fs, fs.local_top)
        end
    elseif tag == "funcdef" then
        if not fs.is_chunk then
            local cl = emit_closure(fs, stmt.func)
            if stmt.tparts ~= nil and #stmt.tparts == 1 then
                emit_store_ident(fs, stmt.target_ref, cl)
            else
                local obj = compile_single(fs, stmt.target_obj)
                local key = alloc_reg(fs)
                emit(fs, OP_LOADK, key, 0, 0, add_const(fs, 4, stmt.target_last.name))
                emit(fs, OP_SETTABLE, obj, key, cl, 0)
            end
            free_to(fs, fs.local_top)
        end
    elseif tag == "assign" then
        local saved = fs.stack_top
        if #stmt.targets == 1 then
            local vals = eval_values_to_regs(fs, stmt.exps, 1)
            emit_store_target(fs, stmt.targets[1], vals[1])
        else
            -- 多目标赋值：先求值全部目标的 obj/key，再求值全部 RHS，最后依次写入
            local ntargets = #stmt.targets
            local t_objs = {}
            local t_keys = {}
            for i = 1, ntargets do
                local t = stmt.targets[i]
                if t.tag == "field" then
                    t_objs[i] = compile_single(fs, t.obj)
                    local k = alloc_reg(fs)
                    emit(fs, OP_LOADK, k, 0, 0, add_const(fs, 4, t.name))
                    t_keys[i] = k
                elseif t.tag == "index" then
                    t_objs[i] = compile_single(fs, t.obj)
                    t_keys[i] = compile_single(fs, t.key)
                end
            end
            local vals = eval_values_to_regs(fs, stmt.exps, ntargets)
            for i = 1, ntargets do
                local t = stmt.targets[i]
                if t.tag == "ident" then
                    emit_store_ident(fs, t, vals[i])
                else
                    emit(fs, OP_SETTABLE, t_objs[i], t_keys[i], vals[i], 0)
                end
            end
        end
        free_to(fs, saved)
    elseif tag == "callstmt" then
        local saved = fs.stack_top
        compile_exp(fs, stmt.call, false)
        free_to(fs, saved)
    elseif tag == "do" then
        compile_block(fs, stmt.block)
    elseif tag == "if" then
        compile_stmt_if(fs, stmt)
    elseif tag == "while" then
        compile_stmt_while(fs, stmt)
    elseif tag == "repeat" then
        compile_stmt_repeat(fs, stmt)
    elseif tag == "fornum" then
        compile_stmt_fornum(fs, stmt)
    elseif tag == "forin" then
        compile_stmt_forin(fs, stmt)
    elseif tag == "return" then
        compile_stmt_return(fs, stmt)
    elseif tag == "break" then
        local loop = fs.loops[#fs.loops]
        loop.break_jmps[#loop.break_jmps + 1] = emit(fs, OP_JMP, 0, 0, 0, 0)
    elseif tag == "continue" then
        local loop = fs.loops[#fs.loops]
        if loop.continue_ip >= 0 then
            emit(fs, OP_JMP, 0, 0, 0, loop.continue_ip - code_size(fs) - 1)
        else
            loop.continue_jmps[#loop.continue_jmps + 1] = emit(fs, OP_JMP, 0, 0, 0, 0)
        end
    elseif tag == "label" then
        fs.labels[stmt] = code_size(fs)
    elseif tag == "goto" then
        local ip = emit(fs, OP_JMP, 0, 0, 0, 0)
        fs.pending_gotos[#fs.pending_gotos + 1] = { ip = ip, target = stmt.label_node }
    elseif tag == "empty" then
        -- 空语句无指令
    end
    fs.cur_line = prev_line
end

function compile_block(fs, stmts)
    for i = 1, #stmts do
        compile_stmt(fs, stmts[i])
    end
    free_to(fs, fs.local_top)
end

function compile_function(unit, fnode, version_str)
    local p = unit.proto_of[fnode]
    if p == nil then
        local nparams = #fnode.params
        if fnode.vararg then
            nparams = nparams + 1
        end
        local nm = fnode.display_name or fnode.cname or "<anon>"
        if not unit.package_explicit and string.sub(nm, 1, 5) == "main." then
            nm = string.sub(nm, 6)
        end
        p = new_proto(unit, nm, nparams, fnode.vararg == true)
        unit.proto_of[fnode] = p
    end
    local fs = new_compiler(unit, p, fnode, false, version_str)
    fs.cur_line = fnode.line or 0
    local params = fnode.info.params
    for i = 1, #params do
        local b = params[i]
        fs.reg_of[b.id] = i - 1
        if b.boxed then
            emit(fs, OP_NEWBOX, i - 1, 0, 0, 0)
        end
    end
    if fnode.vararg then
        local vb = fnode.info.ctx.vararg_binding
        local vreg = #params
        fs.reg_of[vb.id] = vreg
        if vb.boxed then
            emit(fs, OP_NEWBOX, vreg, 0, 0, 0)
        end
    end
    compile_block(fs, fnode.block)
    if fs.stack_top < 256 and fs.local_top < 256 then
        local r = alloc_reg(fs)
        emit(fs, OP_LOADNIL, r, 0, 0, 0)
        emit(fs, OP_RETURN, r, 1, 0, 0)
    else
        emit(fs, OP_RETURN, 0, 1, 0, 0)
    end
    for i = 1, #fs.pending_gotos do
        local g = fs.pending_gotos[i]
        local tip = fs.labels[g.target]
        if tip == nil then
            error("bc_gen: unresolved goto label")
        end
        patch_sbx(fs, g.ip, tip)
    end
    return p
end

-- ── 序列化 FLBC0001 ──

local function serialize_unit(unit)
    local out = {}
    local n = 0
    local function put(s)
        n = n + 1
        out[n] = s
    end

    put("FLBC0001")
    put(pack_u32(#unit.globals))
    for i = 1, #unit.globals do
        put(pack_str(unit.globals[i]))
    end

    put(pack_u32(#unit.protos))
    for i = 1, #unit.protos do
        local p = unit.protos[i]
        put(pack_str(p.name))
        put(pack_u32(p.param_count))
        put(pack_u8(p.is_vararg and 1 or 0))
        put(pack_u32(p.max_stack))
        put(pack_u8(p.uses_boxes and 1 or 0))

        put(pack_u32(#p.consts))
        for c = 1, #p.consts do
            local kv = p.consts[c]
            put(pack_u8(kv.tag))
            if kv.tag == 1 then
                put(pack_u8(kv.val and 1 or 0))
            elseif kv.tag == 2 then
                put(pack_i64(kv.val))
            elseif kv.tag == 3 then
                put(pack_str(format_float_str(kv.val)))
            elseif kv.tag == 4 then
                put(pack_str(kv.val))
            end
        end

        put(pack_u32(#p.upvalues))
        for u = 1, #p.upvalues do
            local uv = p.upvalues[u]
            put(pack_u8(uv.in_stack and 1 or 0))
            put(pack_u16(uv.idx))
        end

        put(pack_u32(#p.child_protos))
        for ch = 1, #p.child_protos do
            put(pack_u32(p.child_protos[ch]))
        end

        put(pack_u32(#p.code))
        for k = 1, #p.code do
            local inst = p.code[k]
            put(pack_u8(inst.op))
            put(pack_u8(inst.a))
            put(pack_u8(inst.b))
            put(pack_u8(inst.c))
            put(pack_u32(inst.sbx))
            put(pack_u32(p.lines[k] or 0))
        end
    end

    put(pack_u32(#unit.local_funcs))
    for i = 1, #unit.local_funcs do
        put(pack_str(unit.local_funcs[i].name))
        put(pack_u32(unit.local_funcs[i].proto_idx))
    end

    put(pack_u32(#unit.exports))
    for i = 1, #unit.exports do
        put(pack_str(unit.exports[i].name))
        put(pack_u32(unit.exports[i].proto_idx))
    end

    put(pack_u32(unit.init_proto_idx))
    return table.concat(out)
end

-- 主入口：把 chunk + semantic 结果编译为 FLBC0001 二进制字节码串。
function generate(chunk, resolved, opts)
    local version_str = "0.0.1"
    if opts ~= nil and opts.version ~= nil and opts.version ~= "" then
        version_str = opts.version
    end
    local unit = {
        package_explicit = chunk.package_explicit == true,
        protos = {},
        proto_of = {},
        globals = {},
        local_funcs = {},
        exports = {},
        init_proto_idx = -1,
    }

    -- 1. 预收集文件级 local 与 localfunc 名称到 unit.globals
    for i = 1, #chunk.stmts do
        local st = chunk.stmts[i]
        if st.tag == "local" then
            for j = 1, #st.names do
                unit.globals[#unit.globals + 1] = st.names[j]
            end
        elseif st.tag == "localfunc" then
            unit.globals[#unit.globals + 1] = st.name
        end
    end

    -- 2. 预创建所有文件级 funcdef 原型（支持相互递归与前向值引用）
    local file_func_nodes = {}
    for i = 1, #chunk.stmts do
        local st = chunk.stmts[i]
        if st.tag == "funcdef" then
            local f = st.func
            local nparams = #f.params
            if f.vararg then
                nparams = nparams + 1
            end
            local frame_name = chunk.package_explicit and (f.lua_qualified or f.lua_bare) or (f.lua_bare or f.display_name)
            local p = new_proto(unit, frame_name, nparams, f.vararg == true)
            unit.proto_of[f] = p
            file_func_nodes[#file_func_nodes + 1] = f
            if f.lua_bare ~= nil and f.lua_bare ~= "" then
                unit.exports[#unit.exports + 1] = { name = f.lua_bare, proto_idx = p.idx }
            end
            if f.lua_qualified ~= nil and f.lua_qualified ~= "" and f.lua_qualified ~= f.lua_bare then
                unit.exports[#unit.exports + 1] = { name = f.lua_qualified, proto_idx = p.idx }
            end
        elseif st.tag == "localfunc" then
            local f = st.func
            local nparams = #f.params
            if f.vararg then
                nparams = nparams + 1
            end
            local frame_name = chunk.package_explicit and (chunk.package .. "." .. st.name) or st.name
            local p = new_proto(unit, frame_name, nparams, f.vararg == true)
            unit.proto_of[f] = p
            file_func_nodes[#file_func_nodes + 1] = f
            -- 文件级 local function 只在本 chunk 内按名可见。导出加上私有前缀，
            -- 宿主 Call 在裸名不存在时回退查找此前缀；其它 chunk 的按名调用找不到它。
            unit.exports[#unit.exports + 1] = { name = "#chunklocal:" .. st.name, proto_idx = p.idx }
            local qual = chunk.package .. "." .. st.name
            if qual ~= st.name then
                unit.exports[#unit.exports + 1] = { name = "#chunklocal:" .. qual, proto_idx = p.idx }
            end
        end
    end

    -- 3. 编译全部文件级函数体
    for i = 1, #file_func_nodes do
        compile_function(unit, file_func_nodes[i], version_str)
    end

    -- 4. 编译文件级初始化块 __fakelua_init
    local init_p = new_proto(unit, "__fakelua_init", 0, false)
    unit.init_proto_idx = init_p.idx
    local init_fs = new_compiler(unit, init_p, nil, true, version_str)
    compile_block(init_fs, chunk.stmts)
    local nil_r = alloc_reg(init_fs)
    emit(init_fs, OP_LOADNIL, nil_r, 0, 0, 0)
    emit(init_fs, OP_RETURN, nil_r, 1, 0, 0)

    return serialize_unit(unit)
end
