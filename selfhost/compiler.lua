-- 纯 Lua 编译器（自举 Stage 2）：词法（tokenize）+ 解析（parse）+ 语义（resolve）+
-- 代码生成（generate，输出与宿主运行时兼容的 C 翻译单元）。
--
-- 词法部分与 src/compile/flex/scanner.l 逐规则对应：token 种类名与 bison 的 make_* 一致，
-- STRING/NUMBER/IDENTIFIER 的值、token 的起止行列、以及错误信息都按 flex 版本复刻。
-- tokenize(source) 返回数组，每项为
--   { kind=, text=, line=, col=, end_line=, end_col= }
-- 其中 text 只有 NUMBER/IDENTIFIER/STRING 有值（与 bison 语义值对应），其余为 ""。
-- 位置与 flex 一致：行列 1-based，列按字节计，CRLF/CR/LF 均算一个换行；
-- end 是最后一个字节之后的位置（与 yy::location 的 begin/end 语义相同）。
-- 词法错误用 error() 抛出，消息与 scanner.l 的 syntax_error 文案一致。

package "main"

local function tokenize(source)
    local tokens = {}
    local pos = 1
    local line = 1
    local col = 1
    local len = #source

    local function byte_at(p)
        if p > len then
            return -1
        end
        return string.byte(source, p)
    end

    local function char_at(p)
        return string.sub(source, p, p)
    end

    local function is_digit_b(b)
        return b >= 48 and b <= 57
    end

    local function is_alpha_b(b)
        return (b >= 65 and b <= 90) or (b >= 97 and b <= 122) or b == 95
    end

    local function is_alnum_b(b)
        return is_alpha_b(b) or is_digit_b(b)
    end

    local function is_hex_b(b)
        return is_digit_b(b) or (b >= 65 and b <= 70) or (b >= 97 and b <= 102)
    end

    -- 消耗一个换行（CRLF / LFCR 算一个，单独的 CR 或 LF 也算一个），行+1、列回到 1。
    local function advance_newline()
        local first = byte_at(pos)
        pos = pos + 1
        local nb = byte_at(pos)
        if (nb == 10 or nb == 13) and nb ~= first then
            pos = pos + 1
        end
        line = line + 1
        col = 1
    end

    local function advance_plain()
        pos = pos + 1
        col = col + 1
    end

    local function emit(kind, text, begin_line, begin_col)
        tokens[#tokens + 1] = {
            kind = kind,
            text = text,
            line = begin_line,
            col = begin_col,
            end_line = line,
            end_col = col,
        }
    end

    -- 长括号层级：p 处是 '[' 时返回层级数（[=*[ 的 = 个数），不是长括号起始时返回 -1。
    local function long_level_at(p)
        if byte_at(p) ~= 91 then
            return -1
        end
        local j = p + 1
        local lvl = 0
        while byte_at(j) == 61 do
            j = j + 1
            lvl = lvl + 1
        end
        if byte_at(j) == 91 then
            return lvl
        end
        return -1
    end

    -- 短字符串扫描（对应 scanner.l 的 scan_short_string）：raw 按 flex 的规则构造，
    -- 转义不解码（保留为两字符），\<换行> 归一为 \n 两字符，\z 连同其后空白整体丢弃。
    local function scan_short_string()
        local quote = char_at(pos)
        local raw = quote
        advance_plain()
        while true do
            if pos > len then
                error("unfinished string")
            end
            local cb = byte_at(pos)
            if cb == 10 or cb == 13 then
                error("unfinished string")
            end
            local cch = char_at(pos)
            if cch == quote then
                advance_plain()
                raw = raw .. quote
                return raw
            elseif cch == "\\" then
                advance_plain()
                if pos > len then
                    error("unfinished string")
end
                local eb = byte_at(pos)
                local ech = char_at(pos)
                if eb == 10 or eb == 13 then
                    advance_newline()
                    raw = raw .. "\\n"
                elseif ech == "z" then
                    advance_plain()
                    while true do
                        local wb = byte_at(pos)
                        if wb == 32 or wb == 9 or wb == 12 or wb == 11 then
                            advance_plain()
                        elseif wb == 10 or wb == 13 then
                            advance_newline()
                        else
                            break
                        end
                    end
                else
                    advance_plain()
                    raw = raw .. "\\" .. ech
end
            else
                advance_plain()
                raw = raw .. cch
            end
        end
    end

    -- 长字符串扫描（对应 scan_long_string）：首个换行丢弃，内容换行归一为 \n。
    local function scan_long_string(level)
        local raw = "[" .. string.rep("=", level) .. "["
        for _ = 1, level + 2 do
            advance_plain()
        end
        local fb = byte_at(pos)
        if fb == 10 or fb == 13 then
            advance_newline()
        end
        while true do
            if pos > len then
                error("unfinished long string")
            end
            local cb = byte_at(pos)
            local cch = char_at(pos)
            if cb == 10 or cb == 13 then
                advance_newline()
                raw = raw .. "\n"
            elseif cch == "]" then
                advance_plain()
                local eq = 0
                while byte_at(pos) == 61 do
                    advance_plain()
                    eq = eq + 1
end
                if eq == level and byte_at(pos) == 93 then
                    advance_plain()
                    raw = raw .. "]" .. string.rep("=", level) .. "]"
                    return raw
end
                raw = raw .. "]" .. string.rep("=", eq)
            else
                advance_plain()
                raw = raw .. cch
            end
        end
    end

    -- 扫描数字字面量（不带符号），返回结束下标（不含）。与 flex 的 num1/num2 最长匹配一致：
    -- 十进制可带小数与指数；十六进制可带小数与 p 指数；无合法十六进制数字时退回十进制的 "0"，
    -- 交给调用方的 malformed 检查报错（对应 flex 的 {number}[0-9a-zA-Z_.] 规则）。
    local function scan_number_end()
        local i = pos
        if byte_at(i) == 48 and (char_at(i + 1) == "x" or char_at(i + 1) == "X") then
            local j = i + 2
            local ndig = 0
            while is_hex_b(byte_at(j)) do
                j = j + 1
                ndig = ndig + 1
            end
            local ok = false
            if ndig > 0 then
                ok = true
                if byte_at(j) == 46 then
                    j = j + 1
                    while is_hex_b(byte_at(j)) do
                        j = j + 1
                    end
end
            elseif byte_at(j) == 46 and is_hex_b(byte_at(j + 1)) then
                ok = true
                j = j + 1
                while is_hex_b(byte_at(j)) do
                    j = j + 1
end
            end
            if ok then
                local eb = byte_at(j)
                if eb == 112 or eb == 80 then
                    local k = j + 1
                    local sb = byte_at(k)
                    if sb == 43 or sb == 45 then
                        k = k + 1
                    end
                    local edig = 0
                    while is_digit_b(byte_at(k)) do
                        k = k + 1
                        edig = edig + 1
                    end
                    if edig > 0 then
                        j = k
                    end
end
                return j
            end
        end
        local j = i
        if byte_at(j) == 46 then
            j = j + 1
            while is_digit_b(byte_at(j)) do
                j = j + 1
            end
        else
            while is_digit_b(byte_at(j)) do
                j = j + 1
            end
            if byte_at(j) == 46 then
                j = j + 1
                while is_digit_b(byte_at(j)) do
                    j = j + 1
end
            end
        end
        local eb = byte_at(j)
        if eb == 101 or eb == 69 then
            local k = j + 1
            local sb = byte_at(k)
            if sb == 43 or sb == 45 then
                k = k + 1
            end
            local edig = 0
            while is_digit_b(byte_at(k)) do
                k = k + 1
                edig = edig + 1
            end
            if edig > 0 then
                j = k
            end
        end
        return j
    end

    local keywords = {
        ["and"] = "AND", ["break"] = "BREAK", ["continue"] = "CONTINUE",
        ["do"] = "DO", ["else"] = "ELSE", ["elseif"] = "ELSEIF",
        ["end"] = "END", ["false"] = "FALSES", ["for"] = "FOR",
        ["function"] = "FUNCTION", ["goto"] = "GOTO", ["if"] = "IF",
        ["in"] = "IN", ["local"] = "LOCAL", ["nil"] = "NIL",
        ["not"] = "NOT", ["or"] = "OR", ["repeat"] = "REPEAT",
        ["return"] = "RETURN", ["then"] = "THEN", ["true"] = "TRUE",
        ["until"] = "UNTIL", ["while"] = "WHILE",
    }

    local two_char_ops = {
        [".."] = "CONCAT", ["=="] = "EQUAL", [">="] = "MORE_EQUAL",
        ["<="] = "LESS_EQUAL", ["~="] = "NOT_EQUAL", ["<<"] = "LEFT_SHIFT",
        [">>"] = "RIGHT_SHIFT", ["::"] = "GOTO_TAG", ["//"] = "DOUBLE_SLASH",
    }

    local one_char_ops = {
        ["%"] = "MOD", ["&"] = "BITAND", ["|"] = "BITOR", ["~"] = "BITNOT",
        [">"] = "MORE", ["<"] = "LESS", ["#"] = "NUMBER_SIGN", ["^"] = "POW",
        [";"] = "SEMICOLON", [":"] = "COLON", [","] = "COMMA", ["."] = "DOT",
        ["="] = "ASSIGN", ["-"] = "MINUS", ["+"] = "PLUS", ["*"] = "STAR",
        ["/"] = "SLASH", ["("] = "LPAREN", [")"] = "RPAREN",
        ["{"] = "LCURLY", ["}"] = "RCURLY", ["["] = "LSQUARE", ["]"] = "RSQUARE",
    }

    while pos <= len do
        local cb = byte_at(pos)
        if cb == 10 or cb == 13 then
            advance_newline()
        elseif cb == 32 or cb == 9 then
            advance_plain()
        else
            local begin_line = line
            local begin_col = col
            local cch = char_at(pos)
            if cch == "-" and char_at(pos + 1) == "-" then
                -- 注释：先判长注释 --[=*[
                local lvl = long_level_at(pos + 2)
                if lvl >= 0 then
                    for _ = 1, lvl + 4 do
                        advance_plain()
                    end
                    local done = false
                    while not done do
                        if pos > len then
                            error("unfinished long comment")
                        end
                        local wb = byte_at(pos)
                        if wb == 10 or wb == 13 then
                            advance_newline()
                        elseif char_at(pos) == "]" then
                            advance_plain()
                            local eq = 0
                            while byte_at(pos) == 61 do
                                advance_plain()
                                eq = eq + 1
                            end
                            if eq == lvl and byte_at(pos) == 93 then
                                advance_plain()
                                done = true
                            end
                        else
                            advance_plain()
                        end
                    end
                else
                    advance_plain()
                    advance_plain()
                    while pos <= len do
                        local wb = byte_at(pos)
                        if wb == 10 or wb == 13 then
                            break
                        end
                        advance_plain()
                    end
end
            elseif cch == "\"" or cch == "'" then
                local raw = scan_short_string()
                emit("STRING", raw, begin_line, begin_col)
            elseif cch == "[" and long_level_at(pos) >= 0 then
                local raw = scan_long_string(long_level_at(pos))
                emit("STRING", raw, begin_line, begin_col)
            elseif is_alpha_b(cb) then
                local start = pos
                while pos <= len and is_alnum_b(byte_at(pos)) do
                    advance_plain()
end
                local text = string.sub(source, start, pos - 1)
                local kw = keywords[text]
                if kw ~= nil then
                    emit(kw, "", begin_line, begin_col)
                else
                    emit("IDENTIFIER", text, begin_line, begin_col)
end
            elseif is_digit_b(cb) or (cb == 46 and is_digit_b(byte_at(pos + 1))) then
                local start = pos
                local e = scan_number_end()
                local nb = byte_at(e)
                if is_alnum_b(nb) or nb == 46 then
                    error("malformed number near '" .. string.sub(source, start, e) .. "'")
end
                local text = string.sub(source, start, e - 1)
                while pos < e do
                    advance_plain()
end
                emit("NUMBER", text, begin_line, begin_col)
            elseif string.sub(source, pos, pos + 2) == "..." then
                advance_plain()
                advance_plain()
                advance_plain()
                emit("VAR_PARAMS", "", begin_line, begin_col)
            elseif two_char_ops[string.sub(source, pos, pos + 1)] ~= nil then
                local kind = two_char_ops[string.sub(source, pos, pos + 1)]
                advance_plain()
                advance_plain()
                emit(kind, "", begin_line, begin_col)
            elseif one_char_ops[cch] ~= nil then
                local kind = one_char_ops[cch]
                advance_plain()
                emit(kind, "", begin_line, begin_col)
            else
                error("invalid character: [" .. cch .. "]")
            end
        end
    end
    return tokens
end

-- ── 字符串字面量解码（对应 my_flexer.cpp RemoveQuotes + string_util.cpp ReplaceEscapeChars）──
-- 输入是 lexer 产出的 raw 字符串 token 文本（短字符串保留转义写法但 \z 已由 lexer 去掉、
-- \<换行> 已归一为 \n 两字符；长字符串是整段原文含括号）。输出解码后的字节串。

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

local function utf8_encode(cp)
    if cp <= 0x7F then
        return string.char(cp)
    elseif cp <= 0x7FF then
        return string.char(0xC0 | (cp >> 6), 0x80 | (cp & 0x3F))
    elseif cp <= 0xFFFF then
        return string.char(0xE0 | (cp >> 12), 0x80 | ((cp >> 6) & 0x3F), 0x80 | (cp & 0x3F))
    elseif cp <= 0x1FFFFF then
        return string.char(0xF0 | (cp >> 18), 0x80 | ((cp >> 12) & 0x3F), 0x80 | ((cp >> 6) & 0x3F), 0x80 | (cp & 0x3F))
    elseif cp <= 0x3FFFFFF then
        return string.char(0xF8 | (cp >> 24), 0x80 | ((cp >> 18) & 0x3F), 0x80 | ((cp >> 12) & 0x3F), 0x80 | ((cp >> 6) & 0x3F), 0x80 | (cp & 0x3F))
    end
    return string.char(0xFC | (cp >> 30), 0x80 | ((cp >> 24) & 0x3F), 0x80 | ((cp >> 18) & 0x3F), 0x80 | ((cp >> 12) & 0x3F), 0x80 | ((cp >> 6) & 0x3F), 0x80 | (cp & 0x3F))
end

local function decode_escapes(s)
    local out = {}
    local i = 1
    local n = #s
    while i <= n do
        local c = string.sub(s, i, i)
        if c ~= "\\" then
            out[#out + 1] = c
            i = i + 1
        else
            i = i + 1
            if i > n then
                break
            end
            local e = string.sub(s, i, i)
            local eb = string.byte(e)
            if eb >= 48 and eb <= 57 then
                local val = 0
                local cnt = 0
                while cnt < 3 and i <= n do
                    local db = string.byte(s, i)
                    if db < 48 or db > 57 then
                        break
                    end
                    val = val * 10 + (db - 48)
                    i = i + 1
                    cnt = cnt + 1
end
                if val > 255 then
                    error("ReplaceEscapeChars failed, decimal escape too large \\" .. tostring(val))
end
                out[#out + 1] = string.char(val)
            elseif e == "x" then
                i = i + 1
                local val = 0
                for _ = 1, 2 do
                    if i > n then
                        error("ReplaceEscapeChars failed, invalid hexadecimal escape \\x")
                    end
                    local d = hex_val(string.byte(s, i))
                    if d < 0 then
                        error("ReplaceEscapeChars failed, invalid hexadecimal escape \\x")
                    end
                    val = val * 16 + d
                    i = i + 1
end
                out[#out + 1] = string.char(val)
            elseif e == "u" then
                i = i + 1
                if i > n or string.sub(s, i, i) ~= "{" then
                    error("ReplaceEscapeChars failed, missing '{' in \\u escape")
end
                i = i + 1
                if i > n or hex_val(string.byte(s, i)) < 0 then
                    error("ReplaceEscapeChars failed, hexadecimal digit expected in \\u escape")
end
                local cp = 0
                while i <= n do
                    local d = hex_val(string.byte(s, i))
                    if d < 0 then
                        break
                    end
                    cp = cp * 16 + d
                    if cp > 0x7FFFFFFF then
                        error("ReplaceEscapeChars failed, UTF-8 value too large in \\u escape")
                    end
                    i = i + 1
end
                if i > n or string.sub(s, i, i) ~= "}" then
                    error("ReplaceEscapeChars failed, missing '}' in \\u escape")
end
                i = i + 1
                out[#out + 1] = utf8_encode(cp)
            else
                i = i + 1
                if e == "a" then
                    out[#out + 1] = "\a"
                elseif e == "b" then
                    out[#out + 1] = "\b"
                elseif e == "f" then
                    out[#out + 1] = "\f"
                elseif e == "n" then
                    out[#out + 1] = "\n"
                elseif e == "r" then
                    out[#out + 1] = "\r"
                elseif e == "t" then
                    out[#out + 1] = "\t"
                elseif e == "v" then
                    out[#out + 1] = "\v"
                elseif e == "\\" then
                    out[#out + 1] = "\\"
                elseif e == "\"" then
                    out[#out + 1] = "\""
                elseif e == "'" then
                    out[#out + 1] = "'"
                elseif e == "z" then
                    -- lexer 已去掉 \z 与其后空白，这里仅防御：跳过后续空白
                    while i <= n do
                        local wb = string.byte(s, i)
                        if wb == 32 or wb == 9 or wb == 12 or wb == 11 or wb == 10 or wb == 13 then
                            i = i + 1
                        else
                            break
                        end
                    end
                else
                    out[#out + 1] = e
end
            end
        end
    end
    return table.concat(out)
end

-- raw 是 lexer 的 STRING token 文本：短字符串去引号后解码，长字符串去括号取正文。
local function decode_string_raw(raw)
    local first = string.sub(raw, 1, 1)
    if first == "\"" or first == "'" then
        return decode_escapes(string.sub(raw, 2, #raw - 1))
    end
    -- 长字符串：数层级后剥掉两端长括号
    local i = 2
    local lvl = 0
    while string.sub(raw, i, i) == "=" do
        lvl = lvl + 1
        i = i + 1
    end
    return string.sub(raw, lvl + 3, #raw - lvl - 2)
end
-- ── 解析器 ──
-- 递归下降，语法对齐 bison parser.y 的子集（见文件头说明）。
-- AST 节点是表，tag 字段区分种类，line/col 为起始 token 位置（1-based）。

local function parse(tokens)
    local pos = 1

    local function peek()
        return tokens[pos]
    end

    local function peek_kind()
        local t = tokens[pos]
        if t == nil then
            return "EOF"
        end
        return t.kind
    end

    local function advance()
        local t = tokens[pos]
        pos = pos + 1
        return t
    end

    local function at(kind)
        return peek_kind() == kind
    end

    local function parse_error(msg)
        local t = peek()
        if t ~= nil then
            error(msg .. " at " .. t.line .. ":" .. t.col)
        end
        error(msg)
    end

    local function expect(kind)
        if not at(kind) then
            parse_error("syntax error, unexpected " .. peek_kind() .. ", expecting " .. kind)
        end
        return advance()
    end

    local function new_node(tag, tok)
        local n = { tag = tag }
        if tok ~= nil then
            n.line = tok.line
            n.col = tok.col
        end
        return n
    end

    -- 二元运算符优先级（左低右高，数值与 parser.y 的 %left/%right 层级对应，×2 留出右结合位）
    local binop_info = {
        ["or"] = { prec = 2, right = false, text = "or" },
        ["and"] = { prec = 4, right = false, text = "and" },
        ["<"] = { prec = 6, right = false, text = "<" },
        [">"] = { prec = 6, right = false, text = ">" },
        ["<="] = { prec = 6, right = false, text = "<=" },
        [">="] = { prec = 6, right = false, text = ">=" },
        ["~="] = { prec = 6, right = false, text = "~=" },
        ["=="] = { prec = 6, right = false, text = "==" },
        ["|"] = { prec = 8, right = false, text = "|" },
        ["~"] = { prec = 10, right = false, text = "~" },
        ["&"] = { prec = 12, right = false, text = "&" },
        ["<<"] = { prec = 14, right = false, text = "<<" },
        [">>"] = { prec = 14, right = false, text = ">>" },
        [".."] = { prec = 17, right = true, text = ".." },
        ["+"] = { prec = 18, right = false, text = "+" },
        ["-"] = { prec = 18, right = false, text = "-" },
        ["*"] = { prec = 20, right = false, text = "*" },
        ["/"] = { prec = 20, right = false, text = "/" },
        ["//"] = { prec = 20, right = false, text = "//" },
        ["%"] = { prec = 20, right = false, text = "%" },
        ["^"] = { prec = 23, right = true, text = "^" },
    }
    -- token kind → 运算符文本（词法 token 的 kind 是大写名，这里反查）
    local kind_to_optext = {
        ["OR"] = "or", ["AND"] = "and", ["LESS"] = "<", ["MORE"] = ">",
        ["LESS_EQUAL"] = "<=", ["MORE_EQUAL"] = ">=", ["NOT_EQUAL"] = "~=",
        ["EQUAL"] = "==", ["BITOR"] = "|", ["BITNOT"] = "~", ["BITAND"] = "&",
        ["LEFT_SHIFT"] = "<<", ["RIGHT_SHIFT"] = ">>", ["CONCAT"] = "..",
        ["PLUS"] = "+", ["MINUS"] = "-", ["STAR"] = "*", ["SLASH"] = "/",
        ["DOUBLE_SLASH"] = "//", ["MOD"] = "%", ["POW"] = "^",
    }

    local parse_block
    local parse_stmt
    local parse_exp
    local parse_explist
    local parse_funcbody
    local parse_prefix_chain

    local function parse_table()
        local open = expect("LCURLY")
        local node = new_node("table", open)
        node.fields = {}
        while not at("RCURLY") do
            local field = { key = nil, fieldname = nil }
            if at("LSQUARE") then
                advance()
                field.key = parse_exp(0)
                expect("RSQUARE")
                expect("ASSIGN")
                field.value = parse_exp(0)
            elseif at("IDENTIFIER") and tokens[pos + 1] ~= nil and tokens[pos + 1].kind == "ASSIGN" then
                field.fieldname = advance().text
                advance()
                field.value = parse_exp(0)
            else
                field.value = parse_exp(0)
            end
            node.fields[#node.fields + 1] = field
            if at("COMMA") or at("SEMICOLON") then
                advance()
            else
                break
            end
        end
        expect("RCURLY")
        return node
    end

    local function parse_args()
        if at("LPAREN") then
            advance()
            if at("RPAREN") then
                advance()
                return {}
            end
            local args = parse_explist()
            expect("RPAREN")
            return args
        elseif at("STRING") then
            local t = advance()
            local n = new_node("string", t)
            n.raw = t.text
            return { n }
        elseif at("LCURLY") then
            -- 调用糖的表参数：f{...}（与种子 parser.y 的 args: tableconstructor 对齐；
            -- FUNCTION 糖种子没有——f function() 会把下一条函数定义语句吞掉，必须拒绝该形态）
            return { parse_table() }
        end
        parse_error("syntax error, unexpected " .. peek_kind() .. " in function arguments")
    end

    -- 前缀链：primary（标识符或括号表达式）后跟 .name / [exp] / :name args / args 后缀
    parse_prefix_chain = function()
        local node
        if at("IDENTIFIER") then
            local t = advance()
            node = new_node("ident", t)
            node.name = t.text
        elseif at("LPAREN") then
            local t = advance()
            local inner = parse_exp(0)
            expect("RPAREN")
            node = new_node("paren", t)
            node.e = inner
        else
            parse_error("syntax error, unexpected " .. peek_kind() .. ", expecting identifier or '('")
        end
        while true do
            if at("DOT") then
                local t = advance()
                local name_tok = expect("IDENTIFIER")
                local f = new_node("field", t)
                f.obj = node
                f.name = name_tok.text
                node = f
            elseif at("LSQUARE") then
                local t = advance()
                local key = parse_exp(0)
                expect("RSQUARE")
                local ix = new_node("index", t)
                ix.obj = node
                ix.key = key
                node = ix
            elseif at("COLON") then
                local t = advance()
                local mname = expect("IDENTIFIER").text
                local args = parse_args()
                local call = new_node("call", t)
                call.func = node
                call.method = mname
                call.args = args
                node = call
            elseif at("LPAREN") or at("STRING") or at("LCURLY") then
                local t = peek()
                local args = parse_args()
                local call = new_node("call", t)
                call.func = node
                call.method = nil
                call.args = args
                node = call
            else
                break
            end
        end
        return node
    end

    local function parse_primary()
        local t = peek()
        local k = t.kind
        if k == "NUMBER" then
            advance()
            local n = new_node("number", t)
            n.text = t.text
            return n
        elseif k == "STRING" then
            advance()
            local n = new_node("string", t)
            n.raw = t.text
            return n
        elseif k == "NIL" then
            advance()
            return new_node("nil", t)
        elseif k == "TRUE" then
            advance()
            return new_node("true", t)
        elseif k == "FALSES" then
            advance()
            return new_node("false", t)
        elseif k == "VAR_PARAMS" then
            advance()
            return new_node("vararg", t)
        elseif k == "FUNCTION" then
            return parse_funcbody(advance())
        elseif k == "LCURLY" then
            return parse_table()
        else
            return parse_prefix_chain()
        end
    end

    local function parse_unary_or_primary()
        local t = peek()
        local k = t.kind
        if k == "NOT" or k == "MINUS" or k == "NUMBER_SIGN" or k == "BITNOT" then
            advance()
            local optext = "not"
            if k == "MINUS" then
                optext = "-"
            elseif k == "NUMBER_SIGN" then
                optext = "#"
            elseif k == "BITNOT" then
                optext = "~"
            end
            local operand = parse_exp(20)
            local n = new_node("unop", t)
            n.op = optext
            n.e = operand
            return n
        end
        return parse_primary()
    end

    parse_exp = function(min_prec)
        local left = parse_unary_or_primary()
        while true do
            local t = peek()
            if t == nil then
                break
            end
            local optext = kind_to_optext[t.kind]
            if optext == nil then
                break
            end
            local info = binop_info[optext]
            if info.prec <= min_prec then
                break
            end
            advance()
            local rhs_min = info.prec
            if not info.right then
                rhs_min = info.prec
            else
                rhs_min = info.prec - 1
            end
            local right = parse_exp(rhs_min)
            local n = new_node("binop", t)
            n.op = info.text
            n.l = left
            n.r = right
            left = n
        end
        return left
    end

    parse_explist = function()
        local list = { parse_exp(0) }
        while at("COMMA") do
            advance()
            list[#list + 1] = parse_exp(0)
        end
        return list
    end

    -- 调用方先消费 FUNCTION  token 并传入（节点行号用该 token）
    parse_funcbody = function(ftok)
        expect("LPAREN")
        local params = {}
        local vararg = false
        if not at("RPAREN") then
            while true do
                if at("VAR_PARAMS") then
                    advance()
                    vararg = true
                    break
end
                local p = expect("IDENTIFIER")
                params[#params + 1] = p.text
                if at("COMMA") then
                    advance()
                else
                    break
end
            end
        end
        expect("RPAREN")
        local body = parse_block({ ["END"] = true })
        expect("END")
        local n = new_node("func", ftok)
        n.params = params
        n.vararg = vararg
        n.block = body
        return n
    end

    local function parse_var_chain()
        local node = parse_prefix_chain()
        if node.tag ~= "ident" and node.tag ~= "field" and node.tag ~= "index" then
            parse_error("syntax error: expected variable")
        end
        return node
    end

    local block_terminators = {
        ["END"] = true, ["ELSE"] = true, ["ELSEIF"] = true, ["UNTIL"] = true, ["EOF"] = true,
    }

    parse_block = function(extra_terms)
        local stmts = {}
        while true do
            local k = peek_kind()
            if block_terminators[k] then
                break
            end
            if extra_terms ~= nil and extra_terms[k] then
                break
            end
            local stmt = parse_stmt()
            -- return 后继续收集语句（种子在语义层报 'return' must be the last
            -- statement in a block；解析层提前停会报成 expecting END，类别不对齐）
            if stmt.tag ~= "empty" then
                stmts[#stmts + 1] = stmt
            end
        end
        return stmts
    end

    local function parse_name_list()
        local names = {}
        local attrs = {}
        while true do
            local t = expect("IDENTIFIER")
            names[#names + 1] = t.text
            local attr = ""
            if at("LESS") then
                advance()
                attr = expect("IDENTIFIER").text
                expect("MORE")
            end
            attrs[#attrs + 1] = attr
            if at("COMMA") then
                advance()
            else
                break
            end
        end
        return names, attrs
    end

    parse_stmt = function()
        local t = peek()
        local k = t.kind
        if k == "SEMICOLON" then
            advance()
            return new_node("empty", t)
        elseif k == "LOCAL" then
            advance()
            if at("FUNCTION") then
                local ftok = advance()
                local name_tok = expect("IDENTIFIER")
                local func = parse_funcbody(ftok)
                local n = new_node("localfunc", name_tok)
                n.name = name_tok.text
                n.func = func
                return n
            end
            local names, attrs = parse_name_list()
            local exps = {}
            if at("ASSIGN") then
                advance()
                exps = parse_explist()
            end
            local n = new_node("local", t)
            n.names = names
            n.attrs = attrs
            n.exps = exps
            return n
        elseif k == "FUNCTION" then
            advance()
            local first = expect("IDENTIFIER")
            local parts = { first.text }
            while at("DOT") do
                advance()
                parts[#parts + 1] = expect("IDENTIFIER").text
            end
            local method = nil
            if at("COLON") then
                advance()
                method = expect("IDENTIFIER").text
            end
            local func = parse_funcbody(t)
            if method ~= nil then
                -- 方法定义等价于 function(self, ...)；块级支持，文件级由语义层按种子规则拒绝
                local shifted = { "self" }
                for i = 1, #func.params do
                    shifted[#shifted + 1] = func.params[i]
end
                func.params = shifted
            end
            local n = new_node("funcdef", first)
            n.parts = parts
            n.method = method
            n.func = func
            return n
        elseif k == "IF" then
            advance()
            local n = new_node("if", t)
            n.clauses = {}
            local cond = parse_exp(0)
            expect("THEN")
            n.clauses[#n.clauses + 1] = { cond = cond, block = parse_block(nil) }
            while at("ELSEIF") do
                advance()
                local c2 = parse_exp(0)
                expect("THEN")
                n.clauses[#n.clauses + 1] = { cond = c2, block = parse_block(nil) }
            end
            if at("ELSE") then
                advance()
                n.else_block = parse_block(nil)
            end
            expect("END")
            return n
        elseif k == "WHILE" then
            advance()
            local cond = parse_exp(0)
            expect("DO")
            local body = parse_block(nil)
            expect("END")
            local n = new_node("while", t)
            n.cond = cond
            n.block = body
            return n
        elseif k == "REPEAT" then
            advance()
            local body = parse_block(nil)
            expect("UNTIL")
            local cond = parse_exp(0)
            local n = new_node("repeat", t)
            n.cond = cond
            n.block = body
            return n
        elseif k == "DO" then
            advance()
            local body = parse_block(nil)
            expect("END")
            local n = new_node("do", t)
            n.block = body
            return n
        elseif k == "FOR" then
            advance()
            local first = expect("IDENTIFIER")
            if at("ASSIGN") then
                advance()
                local init = parse_exp(0)
                expect("COMMA")
                local limit = parse_exp(0)
                local step = nil
                if at("COMMA") then
                    advance()
                    step = parse_exp(0)
end
                expect("DO")
                local body = parse_block(nil)
                expect("END")
                local n = new_node("fornum", first)
                n.var = first.text
                n.init = init
                n.limit = limit
                n.step = step
                n.block = body
                return n
            end
            local names = { first.text }
            while at("COMMA") do
                advance()
                names[#names + 1] = expect("IDENTIFIER").text
            end
            expect("IN")
            local exps = parse_explist()
            expect("DO")
            local body = parse_block(nil)
            expect("END")
            local n = new_node("forin", first)
            n.names = names
            n.exps = exps
            n.block = body
            return n
        elseif k == "RETURN" then
            advance()
            local exps = {}
            local nk = peek_kind()
            local exp_starts = {
                ["NUMBER"] = true, ["STRING"] = true, ["IDENTIFIER"] = true, ["NIL"] = true,
                ["TRUE"] = true, ["FALSES"] = true, ["FUNCTION"] = true, ["VAR_PARAMS"] = true,
                ["MINUS"] = true, ["NOT"] = true, ["NUMBER_SIGN"] = true, ["BITNOT"] = true,
                ["LPAREN"] = true, ["LCURLY"] = true,
            }
            if exp_starts[nk] then
                exps = parse_explist()
            end
            -- retstat 可带单个尾随分号（return [explist] [';']），它属于本语句不属于外层
            if at("SEMICOLON") then
                advance()
            end
            local n = new_node("return", t)
            n.exps = exps
            return n
        elseif k == "BREAK" then
            advance()
            return new_node("break", t)
        elseif k == "CONTINUE" then
            advance()
            return new_node("continue", t)
        elseif k == "GOTO" then
            advance()
            local name_tok = expect("IDENTIFIER")
            local n = new_node("goto", t)
            n.name = name_tok.text
            return n
        elseif k == "GOTO_TAG" then
            advance()
            local name_tok = expect("IDENTIFIER")
            expect("GOTO_TAG")
            local n = new_node("label", t)
            n.name = name_tok.text
            return n
        else
            local first = parse_prefix_chain()
            if at("ASSIGN") or at("COMMA") then
                if first.tag ~= "ident" and first.tag ~= "field" and first.tag ~= "index" then
                    parse_error("syntax error: expected variable")
end
                local targets = { first }
                while at("COMMA") do
                    advance()
                    targets[#targets + 1] = parse_var_chain()
end
                expect("ASSIGN")
                local exps = parse_explist()
                local n = new_node("assign", t)
                n.targets = targets
                n.exps = exps
                return n
            end
            if first.tag ~= "call" then
                parse_error("syntax error: unexpected " .. peek_kind())
            end
            local n = new_node("callstmt", t)
            n.call = first
            return n
        end
    end

    -- 入口：先摘 package 声明（三种写法），其余文件级语句只允许声明类。
    local package_name = "main"
    if at("IDENTIFIER") and peek().text == "package" then
        local save = pos
        advance()
        if at("STRING") then
            package_name = decode_string_raw(advance().text)
        elseif at("ASSIGN") then
            advance()
            if not at("STRING") then
                pos = save
            else
                package_name = decode_string_raw(advance().text)
            end
        elseif at("LPAREN") then
            advance()
            if at("STRING") then
                package_name = decode_string_raw(advance().text)
                expect("RPAREN")
            else
                pos = save
            end
        else
            pos = save
        end
    end
    -- 与种子 CheckFileLevelStmts 对齐的类型名（SyntaxTreeTypeToString 输出）
    local file_level_type_names = {
        assign = "Assign", callstmt = "FunctionCall", ["if"] = "If", ["while"] = "While",
        ["repeat"] = "Repeat", ["do"] = "Block", fornum = "ForLoop", forin = "ForIn",
        ["return"] = "Return", ["goto"] = "Goto", label = "Label", ["break"] = "Break", ["continue"] = "Continue",
    }
    local stmts = {}
    while not at("EOF") do
        local stmt = parse_stmt()
        if stmt.tag ~= "empty" then
            if stmt.tag ~= "local" and stmt.tag ~= "localfunc" and stmt.tag ~= "funcdef" then
                local type_name = file_level_type_names[stmt.tag]
                if type_name == nil then
                    type_name = stmt.tag
end
                error("unsupported file-level statement " .. type_name .. ", only local definitions and function definitions are allowed at file level at " .. tostring(stmt.line) .. ":" .. tostring(stmt.col))
            end
            stmts[#stmts + 1] = stmt
        end
    end
    local chunk = new_node("chunk", tokens[1])
    chunk.package = package_name
    chunk.stmts = stmts
    return chunk
end
-- ── 字符串字典序（字节比较）──
-- 注：fakelua 的 < 不支持字符串比较（会走算术路径报错），字典序用字节比较手写。
-- 代码生成清单排序用（保证两次编译输出逐字节一致）。
local function str_less(a, b)
    local n = #a
    if #b < n then
        n = #b
    end
    for i = 1, n do
        local x = string.byte(a, i)
        local y = string.byte(b, i)
        if x ~= y then
            return x < y
        end
    end
    return #a < #b
end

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
    ["container"] = true, ["process"] = true, ["url"] = true, ["flua"] = true,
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

local function resolve(chunk, opts)
    local next_binding_id = 0
    local next_func_seq = 0
    local used_cnames = {}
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

    local function new_binding(name, kind)
        next_binding_id = next_binding_id + 1
        local b = {
            name = name,
            id = next_binding_id,
            kind = kind,
            boxed = false,
            funcnode = nil,
        }
        local san = sanitize(name)
        if kind == "filelocal" then
            b.cname = alloc_cname("__fl_g_" .. san)
        else
            b.cname = alloc_cname("flua_v_" .. san)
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
        }
        if funcnode.cname == nil then
            next_func_seq = next_func_seq + 1
            funcnode.cname = "__fl_func_" .. tostring(next_func_seq)
        end
        if funcnode.display_name == nil then
            funcnode.display_name = funcnode.cname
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
            ctx.vararg_binding = new_binding("...", "param")
            ctx.vararg_binding.funcnode = nil
        end
        local seen_params = {}
        for i = 1, #funcnode.params do
            if seen_params[funcnode.params[i]] then
                error("the param name is duplicated: " .. funcnode.params[i] .. " at " .. tostring(funcnode.line) .. ":" .. tostring(funcnode.col))
            end
            if chunk_const_names[funcnode.params[i]] then
                error("the param name is duplicated: " .. funcnode.params[i] .. " at " .. tostring(funcnode.line) .. ":" .. tostring(funcnode.col))
            end
            seen_params[funcnode.params[i]] = true
            local b = new_binding(funcnode.params[i], "param")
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

    walk_exp = function(ctx, node)
        local tag = node.tag
        if tag == "ident" then
            resolve_ident(ctx, node, false)
        elseif tag == "field" then
            walk_exp(ctx, node.obj)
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
                    dup_key = decode_string_raw(f.key.raw)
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
            return { kind = "string", value = decode_string_raw(node.raw) }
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
                    if ctx.file_scope[stmt.names[i]] ~= nil then
                        error("duplicate global const variable: " .. stmt.names[i] .. " at " .. tostring(stmt.line) .. ":" .. tostring(stmt.col))
                    end
                    local b = new_binding(stmt.names[i], "filelocal")
                    if stmt.exps[i] ~= nil and stmt.exps[i].tag == "func" then
                        b.funcnode = stmt.exps[i]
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
                    if chunk_const_names[stmt.names[i]] then
                        error("local variable conflicts with global constant: " .. stmt.names[i] .. " at " .. tostring(stmt.line) .. ":" .. tostring(stmt.col))
                    end
                    local b = new_binding(stmt.names[i], "local")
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
                b = new_binding(stmt.name, "filelocal")
                ctx.file_scope[stmt.name] = b
            else
                b = new_binding(stmt.name, "local")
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
            local b = new_binding(stmt.var, "local")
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
                local b = new_binding(stmt.names[i], "local")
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
                error("break outside loop at " .. tostring(stmt.line) .. ":" .. tostring(stmt.col))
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
            stmt.func.cname = alloc_cname("flua_fn_" .. sanitize(dotted))
            stmt.func.lua_qualified = qualified
            stmt.func.lua_bare = dotted
            stmt.func.display_name = qualified
            file_funcs[dotted] = stmt.func
            file_funcs[qualified] = stmt.func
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
                info.key = decode_string_raw(k.raw)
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

local function infer_specializations(chunk, resolved)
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
            table.sort(meta_fields, function(a, b) return str_less(ti_field_desc(a), ti_field_desc(b)) end)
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
    if d ~= d then return "NAN" end
    if d == math.huge then return "HUGE_VAL" end
    if d == -math.huge then return "(-HUGE_VAL)" end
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
        puts("    if (LIKELY(k.type_ == VAR_STRINGID)) {")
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
                    puts("        if (FL_INT_FLOAT_EQUAL(" .. ti_c_int_literal(f.int_value) .. ", __fval)) { *__finish = true; return s->" .. f.c_field_name .. "; }")
                else
                    puts("        if (FL_INT_FLOAT_EQUAL(" .. ti_c_int_literal(f.int_value) .. ", __fval)) { s->" .. f.c_field_name .. " = v; tbl->spec_vals[" .. tostring(idx) .. "] = v; tbl->spec_keys[" .. tostring(idx) .. "] = k; *__finish = true; return; }")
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
                    puts("        if (FL_INT_FLOAT_EQUAL(__ival, " .. ti_c_double_literal(f) .. ")) { *__finish = true; return s->" .. f.c_field_name .. "; }")
                else
                    puts("        if (FL_INT_FLOAT_EQUAL(__ival, " .. ti_c_double_literal(f) .. ")) { s->" .. f.c_field_name .. " = v; tbl->spec_vals[" .. tostring(idx) .. "] = v; tbl->spec_keys[" .. tostring(idx) .. "] = k; *__finish = true; return; }")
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

local function emit_table_spec_types(ir, puts, intern, c_escape)
    local names = {}
    for name, _ in pairs(ir.spec_type_metadata) do names[#names + 1] = name end
    table.sort(names)
    for _, sn in ipairs(names) do
        emit_one_spec_type(sn, ir.spec_type_metadata[sn], puts, intern, c_escape)
    end
end

-- ── 代码生成 ──
-- 输出完整 C 翻译单元：运行时头（原文）+ 全局/声明/实现/绑定/清单。
-- 通用 CVar 路径 + 数学参数特化克隆 + 表结构特化类型。
-- 代码严格按语句顺序发射到临时变量，保证求值顺序与 Lua 一致。

local function emit_func_decls(all_funcs, ir, puts)
puts("CVar __fakelua_init(VarClosure *_CL);")
for i = 1, #all_funcs do
    local f = all_funcs[i]
    local params = { "VarClosure *_CL" }
    for j = 1, #f.info.params do
        params[#params + 1] = "CVar " .. f.info.params[j].cname
    end
    if f.vararg then
        params[#params + 1] = "CVar __fakelua_vararg_0"
    end
    puts("CVar " .. f.cname .. "(" .. table.concat(params, ", ") .. ");")
    local mi = ir.math_by_cname[f.cname]
    if mi ~= nil then
        local nspecs = 1 << #mi.indices
        for bitmask = 0, nspecs - 1 do
            local plist = {}
            for j = 1, #mi.param_names do
                local bit = nil
                for k = 1, #mi.indices do
                    if mi.indices[k] == (j - 1) then bit = k - 1; break end
end
                local pname = f.info.params[j].cname
                if bit ~= nil then
                    plist[#plist + 1] = ti_math_ctype(ti_math_kind(bitmask, bit)) .. " " .. pname
                else
                    plist[#plist + 1] = "CVar " .. pname
end
            end
            puts(ti_ret_ctype(mi.ret_types[bitmask]) .. " " .. ti_spec_func_name(f.cname, mi.indices, bitmask) .. "(" .. table.concat(plist, ", ") .. ");")
        end
        puts("CVar " .. f.cname .. "__dyn(" .. table.concat(params, ", ") .. ");")
    end
end

end

local function emit_func_impls(all_funcs, bodies, ir, puts, puts_all, spec_entry_lines, spec_exit_lines, display_of)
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
            local plist, call_args = {}, { "NULL" }
            for j = 1, #mi.param_names do
                local bit = nil
                for k = 1, #mi.indices do
                    if mi.indices[k] == (j - 1) then bit = k - 1; break end
end
                local pname = f.info.params[j].cname
                if bit ~= nil then
                    local kind = ti_math_kind(bitmask, bit)
                    plist[#plist + 1] = ti_math_ctype(kind) .. " " .. pname
                    call_args[#call_args + 1] = ti_box_native(pname, kind)
                else
                    plist[#plist + 1] = "CVar " .. pname
                    call_args[#call_args + 1] = pname
end
            end
            local sn = ti_spec_func_name(f.cname, mi.indices, bitmask)
            local rtc = ti_ret_ctype(mi.ret_types[bitmask])
            puts(rtc .. " " .. sn .. "(" .. table.concat(plist, ", ") .. ") {")
            -- 克隆体目前直接委托 __dyn；__dyn 自己维护栈帧，这里不再压栈/出栈，避免栈回溯重复一帧。
            puts("CVar __fl_fb = " .. f.cname .. "__dyn(" .. table.concat(call_args, ", ") .. ");")
            if rtc == "int64_t" then
                puts("return (__fl_fb.type_ == VAR_INT) ? __fl_fb.data_.i : (int64_t)__fl_fb.data_.f;")
            elseif rtc == "double" then
                puts("return (__fl_fb.type_ == VAR_FLOAT) ? __fl_fb.data_.f : (double)__fl_fb.data_.i;")
            else
                puts("return __fl_fb;")
            end
            puts_all(spec_exit_lines())
            puts("}")
        end
        puts("CVar " .. f.cname .. "__dyn(" .. table.concat(params, ", ") .. ") {")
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
        puts("CVar " .. f.cname .. "(" .. table.concat(params, ", ") .. ") {")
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
            local sn = ti_spec_func_name(f.cname, mi.indices, bitmask)
            local rtc = ti_ret_ctype(mi.ret_types[bitmask])
            local args = {}
            for j = 1, #f.info.params do
                local bit = nil
                for k = 1, #mi.indices do
                    if mi.indices[k] == (j - 1) then bit = k - 1; break end
end
                local pname = f.info.params[j].cname
                if bit ~= nil then
                    args[#args + 1] = pname .. ((ti_math_kind(bitmask, bit) == TI_FLOAT) and ".data_.f" or ".data_.i")
                else
                    args[#args + 1] = pname
end
            end
            if rtc == "int64_t" or rtc == "double" then
                puts("        case " .. tostring(bitmask) .. ": { " .. rtc .. " flua_r_" .. tostring(bitmask) .. " = " .. sn .. "(" .. table.concat(args, ", ") .. "); return " .. ti_box_native("flua_r_" .. tostring(bitmask), mi.ret_types[bitmask]) .. "; }")
            else
                puts("        case " .. tostring(bitmask) .. ": return " .. sn .. "(" .. table.concat(args, ", ") .. ");")
            end
        end
        puts("    }")
        puts("    return kNil;")
        puts("}")
    else
        puts("CVar " .. f.cname .. "(" .. table.concat(params, ", ") .. ") {")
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
            puts("    { (const void *)" .. ti_spec_func_name(f.cname, mi.indices, bitmask) .. ", " .. c_escape(display_of(f)) .. ", " .. tostring(f.line or 1) .. ", 0 },")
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


local function generate(chunk, resolved, runtime_header, source_name, opts, ir)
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

    local function generate_body(funcnode, ctx, is_chunk)
        local lines = {}
        local temps = {}
        local temp_counter = 0
        local cache_counter = 0
        local loop_stack = {}
        local label_stack = {}
        local label_counter = 0

        local function emit(s)
            lines[#lines + 1] = s
        end

        local function loc_set(line_no)
            emit("#line " .. tostring(line_no) .. " " .. c_escape(source_name))
            emit("#if FL_SPEC_TRACK_FRAME")
            emit("FL_LOC_SET(fl_lua_file, " .. tostring(line_no) .. ");")
            emit("#endif")
        end

        local function new_temp(prefix)
            temp_counter = temp_counter + 1
            local name = prefix .. "_" .. tostring(temp_counter)
            temps[#temps + 1] = "CVar " .. name .. ";"
            return name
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
                return b.cname
            elseif ref.kind == "upvalue" then
                return "FlLoadUpvalueBox(_CL->upvalues[" .. tostring(ref.index) .. "])"
            elseif ref.kind == "filelocal" then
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
        }

        gen_call = function(node)
            local result = new_temp("flua_call")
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
            elseif (node.func.tag == "field" or node.func.tag == "index") and native_chain_name(gen_chain_root(node.func)) ~= nil then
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
                elseif iname == "string.format" and #iargs == 2 and node.args[1] ~= nil and node.args[1].tag == "string" and decode_string_raw(node.args[1].raw) == "%d" then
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
                if a0.tag == "string" and decode_string_raw(a0.raw) == "#" then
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
                local sid = intern(decode_string_raw(node.raw))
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
                local t = new_temp("flua_op")
                emit(t .. " = FlGetTableStrId(" .. obj .. ", __fakelua_cache_sid_" .. tostring(intern(node.name)) .. ");")
                return t
            elseif tag == "index" then
                local obj = gen_single(node.obj)
                local t = new_temp("flua_op")
                if node.key.tag == "number" then
                    local kv = tonumber(node.key.text)
                    if kv ~= nil and math.type(kv) == "integer" then
                        emit(t .. " = FlGetTableInt(" .. obj .. ", (int64_t)(" .. tostring(kv) .. "));")
                        return t
                    end
                elseif node.key.tag == "string" then
                    local sid = intern(decode_string_raw(node.key.raw))
                    emit(t .. " = FlGetTableStrId(" .. obj .. ", __fakelua_cache_sid_" .. tostring(sid) .. ");")
                    return t
end
                local key = gen_single(node.key)
                emit(t .. " = FlGetTable(" .. obj .. ", " .. key .. ");")
                return t
            elseif tag == "func" then
                return make_closure_fragment(node)
            elseif tag == "call" then
                return gen_call(node)
            elseif tag == "table" then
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
                        if f.key.tag == "string" then
                            local sid = intern(decode_string_raw(f.key.raw))
                            local v = gen_single(f.value)
                            emit("FlSetTableStrId(" .. t .. ", __fakelua_cache_sid_" .. tostring(sid) .. ", " .. v .. ");")
                        elseif f.key.tag == "number" and not ti_is_float_text(f.key.text) then
                            local v = gen_single(f.value)
                            emit("FlSetTableInt(" .. t .. ", (int64_t)(" .. f.key.text .. "), " .. v .. ");")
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
                return t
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
                emit("FlSetTableStrId(" .. obj .. ", __fakelua_cache_sid_" .. tostring(intern(target.name)) .. ", " .. value_frag .. ");")
            elseif target.tag == "index" then
                local obj = gen_single(target.obj)
                if target.key.tag == "number" then
                    local kv = tonumber(target.key.text)
                    if kv ~= nil and math.type(kv) == "integer" then
                        emit("FlSetTableInt(" .. obj .. ", (int64_t)(" .. tostring(kv) .. "), " .. value_frag .. ");")
                        return
                    end
                elseif target.key.tag == "string" then
                    local sid = intern(decode_string_raw(target.key.raw))
                    emit("FlSetTableStrId(" .. obj .. ", __fakelua_cache_sid_" .. tostring(sid) .. ", " .. value_frag .. ");")
                    return
end
                local key = gen_single(target.key)
                emit("FlSetTable(" .. obj .. ", " .. key .. ", " .. value_frag .. ");")
            else
                error("internal: bad assignment target " .. tostring(target.tag))
            end
        end

        local function emit_return(value_frag)
            emit("#if FL_SPEC_TRACK_FRAME")
            emit("{ CVar __fl_frame_ret = " .. value_frag .. "; FL_LUA_POP(&__fl_saved_frame); return __fl_frame_ret; }")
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

        gen_stmt = function(stmt)
            loc_set(stmt.line or 1)
            local tag = stmt.tag
            if tag == "local" then
local vals = eval_values(stmt.exps, #stmt.names)
                for i = 1, #stmt.names do
                    local b = stmt.bindings[i]
                    if is_chunk then
                        emit(b.cname .. " = " .. vals[i] .. ";")
                    elseif b.boxed then
                        emit("CVar * " .. b.boxname .. " = FlAllocUpvalueBox(_S, FL_IN_CONST_INIT);")
                        emit("FlStoreUpvalueBox(_S, " .. b.boxname .. ", " .. vals[i] .. ");")
                    else
                        emit("CVar " .. b.cname .. " = " .. vals[i] .. ";")
                    end
end
                -- 多余表达式仍须求值（副作用），与种子 CompileStmtLocalVar 一致。
                for i = #stmt.names + 1, #stmt.exps do
                    gen_exp(stmt.exps[i])
end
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
                    local vals = eval_values(stmt.exps, 1)
                    store_target(stmt.targets[1], vals[1])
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
                    local cfrag = gen_single(clause.cond)
                    emit("if (FlIsTrue(" .. cfrag .. ")) {")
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
                emit("while (1) {")
                local cfrag = gen_single(stmt.cond)
                emit("if (!(FlIsTrue(" .. cfrag .. "))) break;")
                loop_stack[#loop_stack + 1] = { cont = nil }
                gen_block(stmt.block)
                loop_stack[#loop_stack] = nil
                emit("}")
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
                    local cfrag = gen_single(stmt.cond)
                    emit("if (FlIsTrue(" .. cfrag .. ")) break;")
end)
                loop_stack[#loop_stack] = nil
                emit("} while (1);")
            elseif tag == "fornum" then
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
                    emit_return("kNil")
                elseif #stmt.exps == 1 then
                    local e = stmt.exps[1]
                    if is_expandable(e) then
                        emit_return(gen_exp(e))
                    else
                        emit_return(gen_single(e))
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
                        emit_return("FlCombineMulti(_S, " .. tostring(nprefix) .. ", " .. arr .. ", " .. gen_exp(last) .. ")")
                    else
                        local vals = {}
                        for i = 1, #stmt.exps do
                            vals[#vals + 1] = gen_single(stmt.exps[i])
                        end
                        emit_return("FlMakeMulti(_S, " .. tostring(#vals) .. ", " .. table.concat(vals, ", ") .. ")")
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
    for i = 1, #all_funcs do
        local f = all_funcs[i]
        bodies[f] = generate_body(f, f.info.ctx, false)
    end
    local chunk_body = generate_body(nil, chunk_ctx, true)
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
            puts(list[i])
        end
    end

    puts("// Generated by FakeLua selfhost compiler")
    -- TCC JIT uses -nostdinc/-nostdlib; emit the same freestanding preamble as seed c_gen.
    puts("#ifdef __TINYC__")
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
    emit_table_spec_types(ir, puts, intern, c_escape)

    local file_locals = {}
    local chunk_localfunc_names = {}
    for i = 1, #chunk.stmts do
        local stmt = chunk.stmts[i]
        if stmt.tag == "local" then
            for j = 1, #stmt.bindings do
                file_locals[#file_locals + 1] = stmt.bindings[j]
            end
        elseif stmt.tag == "localfunc" then
            file_locals[#file_locals + 1] = stmt.binding
            chunk_localfunc_names[stmt.func] = stmt.name
        end
    end
    for i = 1, #file_locals do
        puts("static CVar " .. file_locals[i].cname .. ";")
    end

    emit_func_decls(all_funcs, ir, puts)

    -- chunk 函数
    puts("CVar __fakelua_init(VarClosure *_CL) {")
    puts("    if (fl_const_alloc != &fl_const_alloc_false) __fakelua_init_flag__ = true;")
    puts("    fl_lua_loc.file = fl_lua_file;")
    puts("    FakeluaRegisterLuaLoc(_S, FAKELUA_JIT_TYPE, &fl_lua_loc);")
    puts_all(spec_entry_lines("(main chunk)", 1))
    for i = 1, #chunk_body.temps do
        puts(chunk_body.temps[i])
    end
    for i = 1, #file_locals do
        puts(file_locals[i].cname .. " = (CVar){.type_ = VAR_NIL};")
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
            if string.sub(d, 1, 5) == "main." then
                return string.sub(d, 6)
            end
            return d
        end
        if f.lua_qualified ~= nil then
            local d = f.lua_qualified
            if string.sub(d, 1, 5) == "main." then
                return string.sub(d, 6)
            end
            return d
        end
        return f.cname
    end

    emit_func_impls(all_funcs, bodies, ir, puts, puts_all, spec_entry_lines, spec_exit_lines, display_of)

    emit_fn_map(all_funcs, ir, puts, c_escape, display_of)

    puts("void *__fakelua_bind(void *s, void *temp, void *constant, const char *file, int64_t (*intern)(void *, const char *, size_t), void *active_loc, const void *vm_ver, void *lua_frames, int *lua_depth, const void *const_alloc) {")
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
            add_entry(chunk_localfunc_names[f], f)
            add_entry(package_name .. "." .. chunk_localfunc_names[f], f)
        else
            add_entry(f.cname, f)
        end
    end
    entries[#entries + 1] = { name = "__fakelua_init", addr = "__fakelua_init", params = 0, vararg = false }
    table.sort(entries, function(a, b)
        return str_less(a.name, b.name)
    end)
    puts("typedef struct FlAotFunction { const char *lua_name; const void *addr; int params_count; int is_vararg; } FlAotFunction;")
    puts("const FlAotFunction __fakelua_aot_manifest[] = {")
    for i = 1, #entries do
        local e = entries[i]
        puts("    {" .. c_escape(e.name) .. ", (const void *)" .. e.addr .. ", " .. tostring(e.params) .. ", " .. (e.vararg and "1" or "0") .. "},")
    end
    puts("};")
    puts("const unsigned int __fakelua_aot_manifest_count = " .. tostring(#entries) .. ";")

    -- 返回段列表而非拼好的大字符串：完整 TU 可超 arena 单块上限（1MB），
    -- 调用方逐段写出，避免一次性 table.concat 的大分配。
    -- 若 opts.out_path 已流式写出，则关闭文件并返回哨兵表。
    if out_file ~= nil then
        out_file:close()
        return { streamed = true, path = opts.out_path }
    end
    return out
end
-- BEGIN EMBEDDED RUNTIME (generated by selfhost/gen_embedded_runtime.lua from src/compile/c_runtime_cov.h; do not edit by hand)
local embedded_chunk_1 = [=[#include <math.h>

// 运行期报错定位槽。字段顺序与类型必须和 state/state.h 的 fakelua::LuaLoc 一致：
// 生成的代码直接按这个布局读写 State 上的实例。
typedef struct FlLuaLoc {
    const char *file;
    int line;
} FlLuaLoc;

typedef struct VarString {
    int size_;
    uint32_t hash_;
    char data_[0];
} VarString;

typedef struct VarTable VarTable;
typedef struct VarMulti VarMulti;
typedef struct VarClosure VarClosure;

typedef struct CVar {
    int type_;
    int flag_;

    union {
        bool b;
        int64_t i;
        double f;
        VarString *s;
        VarTable *t;
        VarMulti *m;
        VarClosure *cl;
    } data_;
} CVar;

typedef struct VarClosure {
    void *func_ptr;
    int upvalue_count;
    int expected_arg_count;
    bool is_vararg;
    const char *code_str;
    CVar *upvalues[0];
} VarClosure;

// 编译期断言：确保 CVar 大小为 16 字节
typedef char check_cvar_size[sizeof(CVar) == 16 ? 1 : -1];

typedef struct VarEntry {
    CVar key;
    CVar val;
    uint32_t hash;
} VarEntry;

typedef struct TableNode {
    VarEntry entry;
    uint32_t next;
    uint32_t active_pos;
} TableNode;

struct VarTable;

typedef CVar (*SpecGetFn)(VarTable *tbl, CVar k, bool *finish);
typedef void (*SpecSetFn)(VarTable *tbl, CVar k, CVar v, bool *finish);

struct VarTable {
    uint32_t count_;
    uint32_t bucket_count_;
    TableNode *nodes_;
    uint32_t *active_list_;
    VarEntry quick_data_[8];
    uint32_t free_list_idx_;
    void *spec;
    SpecGetFn spec_get;
    SpecSetFn spec_set;
    CVar *spec_keys;
    CVar *spec_vals;
    uint32_t spec_count;
    /* 连续整数键前缀长度（# 运算符结果）的缓存。seq_len_valid_ == 0 代表缓存无效，
       需要重算——因此把 VarTable 整体清零的分配路径天然落在安全的重算分支上。 */
    uint32_t seq_len_valid_;
    int64_t seq_len_;
    /* 数组部分：整数键 1..arr_size_ 只存放在 arr_ 中（允许 nil 空洞），哈希部分不含 [1, arr_size_+1]
       范围内的整数键。arr_size_ 只增不减，遍历时偏移保持稳定。spec 表不使用数组部分。
       哈希部分写满时按 Lua 的规则（整数键占用率 > 50%）把整数键迁入数组，见 FlArrTryResize。 */
    CVar *arr_;
    uint32_t arr_size_;
    uint32_t arr_cap_;
};

typedef struct State State;

#define LIKELY(x) __builtin_expect(!!(x), 1)
#define UNLIKELY(x) __builtin_expect(!!(x), 0)

#define STR_SIZE(s) ((s)->size_)
#define STR_DATA(s) ((s)->data_)

enum {
    VAR_NIL = 0,
    VAR_BOOL = 1,
    VAR_INT = 2,
    VAR_FLOAT = 3,
    VAR_STRING = 4,
    VAR_STRINGID = 5,
    VAR_TABLE = 6,
    VAR_MULTI = 7,
    VAR_CLOSURE = 8,
};

// CVar flag bits: 第 0 位表示该变量为只读（const），不可修改其值或表字段。
// __fakelua_init_flag__：false=仍在 __fakelua_init（可填充 const 表）；true=init 已结束。
// init 期间 NEWTABLE/SET_TABLE 创建的表直接打 CONST_FLAG（整棵树，含嵌套）；
// SETTABLE 仅在 init 结束后才因 CONST_FLAG 抛错，以便构造器写字段。
static const bool fl_const_alloc_false = false;
static const bool *fl_const_alloc = &fl_const_alloc_false;
#define FL_IN_CONST_INIT (!__fakelua_init_flag__ || *fl_const_alloc)

#define CONST_FLAG 0x1
#define FL_CHECK_CONST_TABLE(t)                                                                                                                                                                        \
    do {                                                                                                                                                                                               \
        if (UNLIKELY(((t).flag_ & CONST_FLAG) && !FL_IN_CONST_INIT)) {                                                                                                                                 \
            FL_RAISE(_S, "attempt to modify a const table");                                                                                                                                           \
        }                                                                                                                                                                                              \
    } while (0)
#define FL_CHECK_CONST_TABLE_HINT(t)                                                                                                                                                                   \
    do {                                                                                                                                                                                               \
        if (UNLIKELY(((t).flag_ & CONST_FLAG) && !FL_IN_CONST_INIT)) {                                                                                                                                 \
            FL_RAISE_HINT(_S, "attempt to modify a const table");                                                                                                                                      \
        }                                                                                                                                                                                              \
    } while (0)

/* 探测整数键 k 是否存在且值非 nil。查找逻辑与 FlGetTableInt 一致，但直接作用于
   VarTable*，供序列长度计算与缓存维护复用。必须查 spec：特化表的 1..n 只在
   spec 里，不在 quick/nodes。以前从 spec_count 起扫，等于把字段个数当成 #。 */
static inline bool FlTableHasIntKey(VarTable *t, int64_t k) {
    if (t->spec_get) {
        CVar key_cvar;
        key_cvar.type_ = VAR_INT;
        key_cvar.flag_ = 0;
        key_cvar.data_.i = k;
        bool __finish = false;
        CVar __r = t->spec_get(t, key_cvar, &__finish);
        if (__finish) return __r.type_ != VAR_NIL;
    }
    if ((uint64_t) k - 1 < (uint64_t) t->arr_size_) {
        return t->arr_[k - 1].type_ != VAR_NIL;
    }
    if (t->spec_count > 0 && t->spec_keys && t->spec_vals) {
        uint32_t i;
        for (i = 0; i < t->spec_count; ++i) {
            if (t->spec_keys[i].type_ == VAR_INT && t->spec_keys[i].data_.i == k && t->spec_vals[i].type_ != VAR_NIL) {
                return true;
            }
        }
    }
    if (LIKELY(t->bucket_count_ == 0)) {
        uint32_t i;
        for (i = 0; i < t->count_; ++i) {
            if (t->quick_data_[i].key.type_ == VAR_INT && t->quick_data_[i].key.data_.i == k && t->quick_data_[i].val.type_ != VAR_NIL) {
                return true;
            }
        }
        return false;
    } else {
        uint32_t h = (uint32_t) (k ^ (k >> 32));
        uint32_t mask = t->bucket_count_ - 1;
        TableNode *curr = &t->nodes_[h & mask];
        while (1) {
            if (curr->entry.key.type_ == VAR_INT && curr->entry.key.data_.i == k && curr->entry.val.type_ != VAR_NIL) {
                return true;
            }
            if (curr->next == 0xFFFFFFFF) return false;
            curr = &t->nodes_[curr->next];
        }
    }
}

/* 从 base 起向上数连续存在的整数键，返回前缀长度。*/
static inline int64_t FlSeqScanFrom(VarTable *t, int64_t base) {
    while (base < INT64_MAX && FlTableHasIntKey(t, base + 1)) {
        base++;
    }
    return base;
}

/* 带 spec 的表字段布局在构造期固定且规模很小，不参与缓存，每次直接重算。*/
static inline bool FlSeqCacheable(VarTable *t) {
    return t->spec == NULL && t->spec_count == 0;
}

static inline int64_t FlGetTableSeqLen(VarTable *t) {
    if (!t) return 0;
    if (UNLIKELY(!FlSeqCacheable(t))) {
        /* spec_count 是特化字段总数（含字符串键），不是数组前缀。从 0 起扫。 */
        return FlSeqScanFrom(t, 0);
    }
    if (LIKELY(t->seq_len_valid_ != 0)) {
        return t->seq_len_;
    }
    t->seq_len_ = FlSeqScanFrom(t, 0);
    t->seq_len_valid_ = 1;
    return t->seq_len_;
}

/* 在整数键写入完成后同步序列长度缓存。缓存无效时什么都不做，交由下一次
   FlGetTableSeqLen 懒重算——这保证漏挂钩的写入路径只会退化性能而不会算错长度。
   本函数对同一次写入重复调用是幂等的。 */
static inline void FlSeqNoteIntSet(VarTable *t, int64_t k, bool is_nil) {
    if (!t || t->seq_len_valid_ == 0) return;
    if (UNLIKELY(!FlSeqCacheable(t))) {
        t->seq_len_valid_ = 0;
        return;
    }
    if (is_nil) {
        /* t[k] 变为 nil，前缀在 k-1 处截断；1..k-1 都还在，故新长度恰为 k-1。*/
        if (k >= 1 && k <= t->seq_len_) {
            t->seq_len_ = k - 1;
        }
        return;
    }
    /* 只有正好补上 t[len+1] 才会延长前缀，随后继续吸收先前写入的更高键。*/
    if (t->seq_len_ < INT64_MAX && k == t->seq_len_ + 1) {
        t->seq_len_ = FlSeqScanFrom(t, k);
    }
}

/* NativeObject Wrap 惰性快照：pairs/GET_TABLE_ENTRY 读 spec_count 前调用。非 Native 表 no-op。 */
extern void FlEnsureNativeSpecSnapshot(VarTable *t);

static inline void FlEnsureNativeSpecSnapshotInline(VarTable *t) {
    if (UNLIKELY(t != NULL && t->spec != NULL)) {
        FlEnsureNativeSpecSnapshot(t);
    }
}

#define TABLE_SIZE(t) ((t)->count_ + (t)->spec_count + (t)->arr_size_)

typedef struct VarMulti {
    uint32_t count;
    CVar vars[0];
} VarMulti;

typedef struct FlHeapSlot {
    char *curr;
    char *end;
} FlHeapSlot;

extern void *FakeluaAlloc(State *s, size_t size, bool is_const);

static inline void *FlFastAlloc(State *state, size_t size, bool is_const) {
    FlHeapSlot *hs = (is_const || FL_IN_CONST_INIT) ? (FlHeapSlot *) fl_const_heap : (FlHeapSlot *) fl_temp_heap;
    if (LIKELY(hs != NULL)) {
        size_t aligned_size = (size + 15) & ~(size_t) 15;
        char *c = hs->curr;
        if (LIKELY(c != NULL && aligned_size >= size && hs->end >= c && (size_t) (hs->end - c) >= aligned_size)) {
            hs->curr = c + aligned_size;
            return (void *) c;
        }
    }
    return FakeluaAlloc(state, size, is_const);
}

static inline CVar FlAllocMulti(State *state, uint32_t count) {
    VarMulti *m = (VarMulti *) FlFastAlloc(state, sizeof(VarMulti) + count * sizeof(CVar), FL_IN_CONST_INIT);
    m->count = count;
    CVar res;
    res.type_ = VAR_MULTI;
    res.flag_ = 0;
    res.data_.m = m;
    return res;
}

// 设置 multi-value 的元素，避免链接 inter::SetMultiCVarElement（Windows TCC 找不到符号）
static inline void FlSetMultiCVarElement(CVar multi, int idx, CVar val) {
    VarMulti *m = multi.data_.m;
    if (idx >= 0 && idx < (int) m->count) {
        m->vars[idx] = val;
    }
}

static inline CVar FlMakeMulti(State *state, uint32_t count, ...) {
    VarMulti *m = (VarMulti *) FlFastAlloc(state, sizeof(VarMulti) + count * sizeof(CVar), FL_IN_CONST_INIT);
    m->count = count;
    va_list args_list;
    va_start(args_list, count);
    for (uint32_t i = 0; i < count; ++i) {
        m->vars[i] = va_arg(args_list, CVar);
    }
    va_end(args_list);
    CVar res;
    res.type_ = VAR_MULTI;
    res.flag_ = 0;
    res.data_.m = m;
    return res;
}

static inline CVar FlCombineMulti(State *state, uint32_t prefix_count, const CVar *prefix_vars, CVar last) {
    uint32_t last_count = 1;
    const CVar *last_vars = &last;
    if (last.type_ == VAR_MULTI) {
        VarMulti *m = last.data_.m;
        last_count = m->count;
        last_vars = m->vars;
    }

    uint32_t total_count = prefix_count + last_count;
    VarMulti *m = (VarMulti *) FlFastAlloc(state, sizeof(VarMulti) + total_count * sizeof(CVar), FL_IN_CONST_INIT);
    m->count = total_count;

    for (uint32_t i = 0; i < prefix_count; ++i) {
        if (prefix_vars[i].type_ == VAR_MULTI) {
            m->vars[i] = prefix_vars[i].data_.m->count > 0 ? prefix_vars[i].data_.m->vars[0] : (CVar) {VAR_NIL};
        } else {
            m->vars[i] = prefix_vars[i];
        }
    }
    for (uint32_t i = 0; i < last_count; ++i) {
        m->vars[prefix_count + i] = last_vars[i];
    }

    CVar res;
    res.type_ = VAR_MULTI;
    res.flag_ = 0;
    res.data_.m = m;
    return res;
}

static inline CVar FlUnboxMulti(CVar v, uint32_t idx) {
    if (LIKELY(v.type_ != VAR_MULTI)) {
        return (idx == 0) ? v : (CVar) {VAR_NIL};
    }
    VarMulti *m = v.data_.m;
    return (idx < m->count) ? m->vars[idx] : (CVar) {VAR_NIL};
}

static inline CVar FlSliceMulti(State *state, CVar v, uint32_t start_idx) {
    if (v.type_ != VAR_MULTI) {
        return (start_idx == 0) ? v : (CVar) {VAR_NIL};
    }
    VarMulti *m = v.data_.m;
    if (start_idx >= m->count) {
        return (CVar) {VAR_NIL};
    }
    uint32_t count = m->count - start_idx;
    VarMulti *nm = (VarMulti *) FlFastAlloc(state, sizeof(VarMulti) + count * sizeof(CVar), FL_IN_CONST_INIT);
    nm->count = count;
    for (uint32_t i = 0; i < count; ++i) {
        nm->vars[i] = m->vars[start_idx + i];
    }
    CVar res;
    res.type_ = VAR_MULTI;
    res.flag_ = 0;
    res.data_.m = nm;
    return res;
}

#define SET_NIL(v)                                                                                                                                                                                     \
    do {                                                                                                                                                                                               \
        (v).type_ = VAR_NIL;                                                                                                                                                                           \
    } while (0)
#define SET_BOOL(v, val)                                                                                                                                                                               \
    do {                                                                                                                                                                                               \
        (v).type_ = VAR_BOOL;                                                                                                                                                                          \
        (v).data_.i = 0;                                                                                                                                                                               \
        (v).data_.b = (val);                                                                                                                                                                           \
    } while (0)
#define SET_INT(v, val)                                                                                                                                                                                \
    do {                                                                                                                                                                                               \
        (v).type_ = VAR_INT;                                                                                                                                                                           \
        (v).data_.i = (val);                                                                                                                                                                           \
    } while (0)
#define SET_FLOAT(v, val)                                                                                                                                                                              \
    do {                                                                                                                                                                                               \
        double __f = (val);                                                                                                                                                                            \
        (v).type_ = VAR_FLOAT;                                                                                                                           ]=]
local embedded_chunk_2 = [=[                                              \
        (v).data_.f = __f;                                                                                                                                                                             \
    } while (0)

/* 2^63：精确 double，也是第一个无法放入 int64 的整数。
 * (double)INT64_MAX 会向上舍入成这个值，因此不能用 <= (double)INT64_MAX。 */
#define FL_INT64_FLOAT_EXCL 9223372036854775808.0

static inline int FlDoubleFitsInt64(double d, int64_t *out) {
    double ip;
    if (!isfinite(d)) return 0;
    if (modf(d, &ip) != 0.0) return 0;
    if (ip < (double) INT64_MIN || ip >= FL_INT64_FLOAT_EXCL) return 0;
    *out = (int64_t) ip;
    return 1;
}

#define NORMALIZE_TABLE_KEY(key)                                                                                                                                                                       \
    ({                                                                                                                                                                                                 \
        CVar __k = (key);                                                                                                                                                                              \
        if (UNLIKELY(__k.type_ == VAR_FLOAT)) {                                                                                                                                                        \
            int64_t __i;                                                                                                                                                                               \
            if (FlDoubleFitsInt64(__k.data_.f, &__i)) {                                                                                                                                                \
                __k.type_ = VAR_INT;                                                                                                                                                                   \
                __k.data_.i = __i;                                                                                                                                                                     \
            }                                                                                                                                                                                          \
        }                                                                                                                                                                                              \
        __k;                                                                                                                                                                                           \
    })

#ifdef __cplusplus
extern "C" {
#endif
extern void *FakeluaAlloc(State *s, size_t size, bool is_const);

typedef struct FlCallCache {
    uint64_t version;
    void *target;
    int expected_args;
    uint8_t kind;
    uint8_t is_vararg;
} FlCallCache;

extern void FakeluaThrowError(State *s, const char *msg);
extern void FakeluaThrowSpec(State *s, const char *msg, const char *spec_name, const char *spec_file, int spec_line);
#ifndef FL_SPEC_NAME
#define FL_SPEC_NAME ((const char *) 0)
#define FL_SPEC_FILE ((const char *) 0)
#define FL_SPEC_LINE 0
#endif
#ifndef FAKELUA_JIT_TYPE
#define FAKELUA_JIT_TYPE 0
#endif
#if FAKELUA_JIT_TYPE == 0
extern void FlHostStringLower(char *dst, const char *src, int len);
extern void FlHostStringUpper(char *dst, const char *src, int len);
extern void FlHostStringReverse(char *dst, const char *src, int len);
#endif
/* JIT_TCC == 0。TCC 代码页没有 .eh_frame，调用时写 Lua 帧。GCC 不写，抛错分支带上函数名。 */
#if FAKELUA_JIT_TYPE == 0
#define FL_SPEC_TRACK_FRAME 1
#else
#define FL_SPEC_TRACK_FRAME 0
#endif
#define FL_RAISE(s, msg)                                                                                                                                                                               \
    do {                                                                                                                                                                                               \
        if (!FL_SPEC_TRACK_FRAME && (FL_SPEC_NAME) != (const char *) 0) {                                                                                                                              \
            FakeluaThrowSpec((s), (msg), (FL_SPEC_NAME), (FL_SPEC_FILE), (FL_SPEC_LINE));                                                                                                              \
        } else {                                                                                                                                                                                       \
            FakeluaThrowError((s), (msg));                                                                                                                                                             \
        }                                                                                                                                                                                              \
    } while (0)
// static inline 运行时辅助函数在 Section::Headers 先于函数体预处理，直接写 FL_SPEC_NAME 只能拿到空指针。
// 开启优化（-O3）时经包装宏把调用点的函数名/文件/定义行传进内联体，内联后只在冷抛错分支具象化，热路径无额外指令；
// -O0 与 TCC 不做函数内联，不传额外实参，免掉每次调用的参数搬运。
#if !FL_SPEC_TRACK_FRAME && defined(__OPTIMIZE__)
#define FL_HINT_PARAMS , const char *__fl_fn, const char *__fl_file, int __fl_line
#define FL_HINT_PARAMS_HEAD const char *__fl_fn, const char *__fl_file, int __fl_line,
#define FL_HINT_ARGS , (FL_SPEC_NAME), (FL_SPEC_FILE), (FL_SPEC_LINE)
#define FL_HINT_ARGS_HEAD (FL_SPEC_NAME), (FL_SPEC_FILE), (FL_SPEC_LINE),
#define FL_HINT_PASS , __fl_fn, __fl_file, __fl_line
#define FL_HINT_PASS_HEAD __fl_fn, __fl_file, __fl_line,
#define FL_RAISE_HINT(s, msg)                                                                                                                                                                          \
    do {                                                                                                                                                                                               \
        if (__fl_fn != (const char *) 0) {                                                                                                                                                             \
            FakeluaThrowSpec((s), (msg), __fl_fn, __fl_file, __fl_line);                                                                                                                               \
        } else {                                                                                                                                                                                       \
            FakeluaThrowError((s), (msg));                                                                                                                                                             \
        }                                                                                                                                                                                              \
    } while (0)
#else
#define FL_HINT_PARAMS
#define FL_HINT_PARAMS_HEAD
#define FL_HINT_ARGS
#define FL_HINT_ARGS_HEAD
#define FL_HINT_PASS
#define FL_HINT_PASS_HEAD
#define FL_RAISE_HINT(s, msg) FL_RAISE((s), (msg))
#endif
// GCC 不在热路径写 Lua 帧，抛错时宿主按代码地址查这张表；dispatcher 仅标记数值特化函数的入口分发器。
typedef struct FlLuaFnMap {
    const void *addr;
    const char *lua_name;
    int line;
    int dispatcher;
} FlLuaFnMap;

extern void FakeluaRegisterFnMap(State *s, const void *owner, const FlLuaFnMap *map, int count, const char *file);
extern CVar FakeluaCallByName(State *s, int jit_type, const char *name, int arg_num, ...);
extern CVar FakeluaCallByNameCached(State *s, int jit_type, const char *name, FlCallCache *cache, int arg_num, ...);
extern CVar FakeluaCallNativeCached(State *s, const void *native_entry_ptr, int arg_num, CVar *args);
extern CVar FakeluaAllocMultiCVar(State *s, int count);
extern void FakeluaSetMultiCVarElement(CVar *multi, int idx, CVar val);
extern CVar FlEvalLoadClosure(State *state, VarClosure *cl, int arg_num, const CVar *args);
extern CVar FakeluaInterpCall(State *state, VarClosure *cl, int arg_num, const CVar *args);
extern CVar FakeluaPromoteConstBoxValue(State *state, CVar val);
// 当前执行引擎上下文（供 JIT C 代码调用闭包前后维护）：push 切到 jit 并返回上一个引擎，
// pop 恢复。native 对象方法等在闭包内执行时据此登记派回本引擎的异步回调。
extern int FakeluaJitContextPush(State *s, int jit);
extern void FakeluaJitContextPop(State *s, int prev);
extern void FakeluaRegisterLuaLoc(State *s, int jit_type, FlLuaLoc *loc);
#ifdef __cplusplus
}
#endif

// 记录当前执行的 Lua 语句位置：__fakelua_bind 将 fl_active_loc 指向 State 上的活动槽位；
// fl_lua_loc 作为兜底与 RegisterLuaLoc 测试观测点保留。
static FlLuaLoc fl_lua_loc = {0, 0};
static FlLuaLoc *fl_active_loc = &fl_lua_loc;
static const uint64_t fl_vm_version_zero = 0;
static const uint64_t *fl_vm_version = &fl_vm_version_zero;
// pcall 用 longjmp 跳出时会跳过 FL_LUA_POP，深度由宿主恢复，指针仍可能指着内层帧。
// 按恢复后的深度定位栈顶槽（超出上限统一落在溢出顶槽 FL_LUA_STACK_MAX），避免写回已出栈的内层帧。
#define FL_LOC_SET(f, l)                                                                                                                                                                               \
    do {                                                                                                                                                                                               \
        if (fl_lua_frames && fl_lua_depth && *fl_lua_depth > 0) {                                                                                                                                      \
            int __fl_top = *fl_lua_depth - 1;                                                                                                                                                          \
            if (__fl_top >= FL_LUA_STACK_MAX) __fl_top = FL_LUA_STACK_MAX;                                                                                                                             \
            fl_active_loc = (FlLuaLoc *) &fl_lua_frames[__fl_top];                                                                                                                                     \
        }                                                                                                                                                                                              \
        fl_active_loc->file = (f);                                                                                                                                                                     \
        fl_active_loc->line = (l);                                                                                                                                                                     \
    } while (0)

// 与 state.h 的 LuaFrame 同布局。file/line 在最前，FL_LOC_SET 写栈顶帧时不会覆盖函数名。
// 0..FL_LUA_STACK_MAX-1 固定保存浅层帧，不回绕覆盖；FL_LUA_STACK_MAX 保存超深递归时的当前最内层帧。
typedef struct FlLuaFrame {
    const char *file;
    int line;
    const char *func;
} FlLuaFrame;

#define FL_LUA_STACK_MAX 256
static FlLuaFrame *fl_lua_frames = 0;
static int *fl_lua_depth = 0;
static FlLuaLoc *fl_active_base = &fl_lua_loc;

static inline void FlLuaPush(const char *func, int line, FlLuaFrame *saved) {
    if (!fl_lua_frames || !fl_lua_depth) return;
    int d = *fl_lua_depth;
    if (d < 0) d = 0;
    int idx = d < FL_LUA_STACK_MAX ? d : FL_LUA_STACK_MAX;
    FlLuaFrame *fr = &fl_lua_frames[idx];
    if (UNLIKELY(d >= FL_LUA_STACK_MAX) && saved) {
        *saved = *fr;
    }
    fr->file = fl_lua_file;
    fr->line = line;
    fr->func = func;
    fl_active_loc = (FlLuaLoc *) fr;
    *fl_lua_depth = d + 1;
}

static inline void FlLuaPop(const FlLuaFrame *saved) {
    if (!fl_lua_depth || *fl_lua_depth <= 0) return;
    int d = *fl_lua_depth - 1;
    *fl_lua_depth = d;
    if (UNLIKELY(d >= FL_LUA_STACK_MAX) && saved && fl_lua_frames) {
        fl_lua_frames[FL_LUA_STACK_MAX] = *saved;
    }
    if (d > 0 && fl_lua_frames) {
        int idx = (d - 1) < FL_LUA_STACK_MAX ? (d - 1) : FL_LUA_STACK_MAX;
        fl_active_loc = (FlLuaLoc *) &fl_lua_frames[idx];
    } else if (fl_active_base) {
        fl_active_loc = fl_active_base;
    }
}

#define FL_LUA_PUSH(func, line, saved) FlLuaPush((func), (line), (saved))
#define FL_LUA_POP(saved) FlLuaPop((saved))

#define kMaxFunctionInputParams 32

#define FL_CONST_BOX_FLAG 0x2

static inline CVar *FlAllocUpvalueBox(State *state, bool is_const) {
    CVar *box = (CVar *) FlFastAlloc(state, sizeof(CVar), is_const);
    box->type_ = VAR_NIL;
    box->flag_ = is_const ? FL_CONST_BOX_FLAG : 0;
    box->data_.i = 0;
    return box;
}

static inline CVar FlLoadUpvalueBox(const CVar *box) {
    CVar v = *box;
    v.flag_ &= ~FL_CONST_BOX_FLAG;
    return v;
}

static inline void FlStoreUpvalueBox(State *state, CVar *box, CVar v) {
    if (UNLIKELY((box->flag_ & FL_CONST_BOX_FLAG) != 0)) {
        if (!FL_IN_CONST_INIT) {
            v = FakeluaPromoteConstBoxValue(state, v);
        }
        v.flag_ |= FL_CONST_BOX_FLAG;
    }
    *box = v;
}

// 注意：is_vararg 必须声明为 int 而非 bool。C17 7.16.1.4 规定 va_start 的最后一个
// 具名形参若类型会受默认实参提升影响（bool/_Bool 会被提升为 int），行为未定义。
// 调用处传入的 true/false 会隐式转换为 int。
static inline CVar FlMakeClosure(State *state, void *func_ptr, int upvalue_count, int expected_arg_count, int is_vararg, ...) {
    VarClosure *cl = (VarClosure *) FlFastAlloc(state, sizeof(VarClosure) + upvalue_count * sizeof(CVar *), FL_IN_CONST_INIT);
    cl->func_ptr = func_ptr;
    cl->upvalue_count = upvalue_count;
    cl->expected_arg_count = expected_arg_count;
    cl->is_vararg = is_vararg;
    cl->code_str = (FAKELUA_JIT_TYPE == 1) ? (const char *) 2 : NULL;
    va_list args_list;
    va_start(args_list, is_vararg);
    for (int i = 0; i < upvalue_count; ++i) {
        cl->upvalues[i] = va_arg(args_list, CVar *);
    }
    va_end(args_list);
    CVar res;
    res.type_ = VAR_CLOSURE;
    res.flag_ = 0;
    res.data_.cl = cl;
    return res;
}

static inline CVar FlMakeClosure0(State *state, void *func_ptr, int expected_arg_count, int is_vararg) {
    VarClosure *cl = (VarClosure *) FlFastAlloc(state, sizeof(VarClosure), FL_IN_CONST_INIT);
    cl->func_ptr = func_ptr;
    cl->upvalue_count = 0;
    cl->expected_arg_count = expected_arg_count;
    cl->is_vararg = is_vararg;
    cl->code_str = (FAKELUA_JIT_TYPE == 1) ? (const char *) 2 : NULL;
    CVar res;
    res.type_ = VAR_CLOSURE;
    res.flag_ = 0;
    res.data_.cl = cl;
    return res;
}

static inline CVar FlMakeClosure1(State *state, void *func_ptr, int expected_arg_count, int is_vararg, CVar *up0) {
    VarClosure *cl = (VarClosure *) FlFastAlloc(state, sizeof(VarClosure) + sizeof(CVar *), FL_IN_CONST_INIT);
    cl->func_ptr = func_ptr;
    cl->upvalue_count = 1;
    cl->expected_arg_count = expected_arg_count;
    cl->is_vararg = is_vararg;
    cl->code_str = (FAKELUA_JIT_TYPE == 1) ? (const char *) 2 : NULL;
    cl->upvalues[0] = up0;
    CVar res;
    res.type_ = VAR_CLOSURE;
    res.flag_ = 0;
    res.data_.cl = c]=]
local embedded_chunk_3 = [=[l;
    return res;
}

static inline CVar FlCallClosureFn(FL_HINT_PARAMS_HEAD State *state, CVar cl_var, int arg_num, ...) {
    if (UNLIKELY(cl_var.type_ != VAR_CLOSURE)) {
        FL_RAISE_HINT(state, "attempt to call a non-function value");
    }
    // 与 FakeluaCallByName 一致：先拦超限，再读 varargs。
    // raw_arg_arr 只有 32 槽，arg_num>32 会栈缓冲溢出。
    if (UNLIKELY(arg_num < 0 || arg_num > (int) kMaxFunctionInputParams)) {
        FL_RAISE_HINT(state, "too many arguments");
    }

    CVar raw_arg_arr[kMaxFunctionInputParams];
    va_list args_list;
    va_start(args_list, arg_num);
    for (int i = 0; i < arg_num; ++i) {
        raw_arg_arr[i] = va_arg(args_list, CVar);
    }
    va_end(args_list);

    VarClosure *cl = cl_var.data_.cl;
    void *addr = cl->func_ptr;
    if (UNLIKELY(addr == NULL)) {
        return FlEvalLoadClosure(state, cl, arg_num, arg_num > 0 ? raw_arg_arr : NULL);
    }
    const bool is_vararg = cl->is_vararg;
    const int expected_arg_count = cl->expected_arg_count;
    const int fixed_arg_count = is_vararg ? (expected_arg_count > 0 ? expected_arg_count - 1 : 0) : expected_arg_count;
    // 形参个数也要限：下面按 expected_arg_count 往 temp_arg_arr（定长 32）里写，
    // 声明了超过上限的形参会栈缓冲溢出（与 vm.cpp 的 CallByNameImpl 一致）。
    if (UNLIKELY(expected_arg_count < 0 || expected_arg_count > (int) kMaxFunctionInputParams)) {
        FL_RAISE_HINT(state, "too many arguments");
    }

    const CVar *arg_arr = NULL;
    const bool last_is_multi = (arg_num > 0 && raw_arg_arr[arg_num - 1].type_ == VAR_MULTI);
    CVar temp_arg_arr[kMaxFunctionInputParams];
    if (LIKELY(!is_vararg && arg_num == expected_arg_count && !last_is_multi)) {
        arg_arr = raw_arg_arr;
    } else {
        CVar flat_args_buf[kMaxFunctionInputParams];
        int flat_count = 0;
        for (int i = 0; i < arg_num; ++i) {
            if (i == arg_num - 1 && raw_arg_arr[i].type_ == VAR_MULTI) {
                VarMulti *m = raw_arg_arr[i].data_.m;
                const int extra = m ? (int) m->count : 0;
                if (flat_count + extra > (int) kMaxFunctionInputParams) {
                    FL_RAISE_HINT(state, "too many arguments");
                }
                if (m) {
                    for (uint32_t j = 0; j < m->count; ++j) {
                        flat_args_buf[flat_count++] = m->vars[j];
                    }
                }
            } else if (raw_arg_arr[i].type_ == VAR_MULTI) {
                VarMulti *m = raw_arg_arr[i].data_.m;
                if (flat_count >= (int) kMaxFunctionInputParams) {
                    FL_RAISE_HINT(state, "too many arguments");
                }
                flat_args_buf[flat_count++] = (m && m->count > 0) ? m->vars[0] : (CVar) {VAR_NIL};
            } else {
                if (flat_count >= (int) kMaxFunctionInputParams) {
                    FL_RAISE_HINT(state, "too many arguments");
                }
                flat_args_buf[flat_count++] = raw_arg_arr[i];
            }
        }

        if (UNLIKELY(is_vararg)) {
            for (int i = 0; i < fixed_arg_count; ++i) {
                temp_arg_arr[i] = i < flat_count ? flat_args_buf[i] : (CVar) {VAR_NIL};
            }
            const int vararg_count = flat_count - fixed_arg_count;
            VarMulti *m = (VarMulti *) FlFastAlloc(state, sizeof(VarMulti) + (vararg_count > 0 ? vararg_count : 0) * sizeof(CVar), FL_IN_CONST_INIT);
            m->count = vararg_count > 0 ? vararg_count : 0;
            for (int i = 0; i < vararg_count; ++i) {
                m->vars[i] = flat_args_buf[fixed_arg_count + i];
            }
            CVar vararg_cvar;
            vararg_cvar.type_ = VAR_MULTI;
            vararg_cvar.flag_ = 0;
            vararg_cvar.data_.m = m;
            temp_arg_arr[fixed_arg_count] = vararg_cvar;
        } else {
            for (int i = 0; i < expected_arg_count; ++i) {
                temp_arg_arr[i] = i < flat_count ? flat_args_buf[i] : (CVar) {VAR_NIL};
            }
        }
        arg_arr = temp_arg_arr;
    }

    if (cl->code_str == (const char *) 1) {
        int npass = expected_arg_count;
        if (is_vararg) {
            npass = fixed_arg_count + 1;
            if (npass < 1) npass = 1;
        }
        return FakeluaInterpCall(state, cl, npass, arg_arr);
    }

#define FCCVAR_0
#define FCCVAR_1 , CVar
#define FCCVAR_2 FCCVAR_1, CVar
#define FCCVAR_3 FCCVAR_2, CVar
#define FCCVAR_4 FCCVAR_3, CVar
#define FCCVAR_5 FCCVAR_4, CVar
#define FCCVAR_6 FCCVAR_5, CVar
#define FCCVAR_7 FCCVAR_6, CVar
#define FCCVAR_8 FCCVAR_7, CVar
#define FCCVAR_9 FCCVAR_8, CVar
#define FCCVAR_10 FCCVAR_9, CVar
#define FCCVAR_11 FCCVAR_10, CVar
#define FCCVAR_12 FCCVAR_11, CVar
#define FCCVAR_13 FCCVAR_12, CVar
#define FCCVAR_14 FCCVAR_13, CVar
#define FCCVAR_15 FCCVAR_14, CVar
#define FCCVAR_16 FCCVAR_15, CVar
#define FCCVAR_17 FCCVAR_16, CVar
#define FCCVAR_18 FCCVAR_17, CVar
#define FCCVAR_19 FCCVAR_18, CVar
#define FCCVAR_20 FCCVAR_19, CVar
#define FCCVAR_21 FCCVAR_20, CVar
#define FCCVAR_22 FCCVAR_21, CVar
#define FCCVAR_23 FCCVAR_22, CVar
#define FCCVAR_24 FCCVAR_23, CVar
#define FCCVAR_25 FCCVAR_24, CVar
#define FCCVAR_26 FCCVAR_25, CVar
#define FCCVAR_27 FCCVAR_26, CVar
#define FCCVAR_28 FCCVAR_27, CVar
#define FCCVAR_29 FCCVAR_28, CVar
#define FCCVAR_30 FCCVAR_29, CVar
#define FCCVAR_31 FCCVAR_30, CVar
#define FCCVAR_32 FCCVAR_31, CVar

#define FCARG_0
#define FCARG_1 , arg_arr[0]
#define FCARG_2 FCARG_1, arg_arr[1]
#define FCARG_3 FCARG_2, arg_arr[2]
#define FCARG_4 FCARG_3, arg_arr[3]
#define FCARG_5 FCARG_4, arg_arr[4]
#define FCARG_6 FCARG_5, arg_arr[5]
#define FCARG_7 FCARG_6, arg_arr[6]
#define FCARG_8 FCARG_7, arg_arr[7]
#define FCARG_9 FCARG_8, arg_arr[8]
#define FCARG_10 FCARG_9, arg_arr[9]
#define FCARG_11 FCARG_10, arg_arr[10]
#define FCARG_12 FCARG_11, arg_arr[11]
#define FCARG_13 FCARG_12, arg_arr[12]
#define FCARG_14 FCARG_13, arg_arr[13]
#define FCARG_15 FCARG_14, arg_arr[14]
#define FCARG_16 FCARG_15, arg_arr[15]
#define FCARG_17 FCARG_16, arg_arr[16]
#define FCARG_18 FCARG_17, arg_arr[17]
#define FCARG_19 FCARG_18, arg_arr[18]
#define FCARG_20 FCARG_19, arg_arr[19]
#define FCARG_21 FCARG_20, arg_arr[20]
#define FCARG_22 FCARG_21, arg_arr[21]
#define FCARG_23 FCARG_22, arg_arr[22]
#define FCARG_24 FCARG_23, arg_arr[23]
#define FCARG_25 FCARG_24, arg_arr[24]
#define FCARG_26 FCARG_25, arg_arr[25]
#define FCARG_27 FCARG_26, arg_arr[26]
#define FCARG_28 FCARG_27, arg_arr[27]
#define FCARG_29 FCARG_28, arg_arr[28]
#define FCARG_30 FCARG_29, arg_arr[29]
#define FCARG_31 FCARG_30, arg_arr[30]
#define FCARG_32 FCARG_31, arg_arr[31]

#define FCCASE(N)                                                                                                                                                                                      \
    case N: {                                                                                                                                                                                          \
        FlLuaLoc __fl_saved_loc = *fl_active_loc;                                                                                                                                                      \
        int __fl_prev_jit = FakeluaJitContextPush(state, (cl->code_str == (const char *) 2 ? 1 : 0));                                                                                                  \
        CVar __fl_ret = ((CVar (*)(VarClosure * FCCVAR_##N))(addr))(cl FCARG_##N);                                                                                                                     \
        FakeluaJitContextPop(state, __fl_prev_jit);                                                                                                                                                    \
        *fl_active_loc = __fl_saved_loc;                                                                                                                                                               \
        return __fl_ret;                                                                                                                                                                               \
    }

    switch (expected_arg_count) {
        FCCASE(0)
        FCCASE(1)
        FCCASE(2)
        FCCASE(3)
        FCCASE(4)
        FCCASE(5)
        FCCASE(6)
        FCCASE(7)
        FCCASE(8)
        FCCASE(9)
        FCCASE(10)
        FCCASE(11)
        FCCASE(12)
        FCCASE(13)
        FCCASE(14)
        FCCASE(15)
        FCCASE(16)
        FCCASE(17)
        FCCASE(18)
        FCCASE(19)
        FCCASE(20)
        FCCASE(21)
        FCCASE(22)
        FCCASE(23)
        FCCASE(24) FCCASE(25) FCCASE(26) FCCASE(27) FCCASE(28) FCCASE(29) FCCASE(30) FCCASE(31) FCCASE(32) default : FL_RAISE_HINT(state, "FlCallClosure: expected_arg_count out of range");
        return (CVar) {VAR_NIL};
    }

#undef FCCASE
#undef FCCVAR_0
#undef FCCVAR_1
#undef FCCVAR_2
#undef FCCVAR_3
#undef FCCVAR_4
#undef FCCVAR_5
#undef FCCVAR_6
#undef FCCVAR_7
#undef FCCVAR_8
#undef FCCVAR_9
#undef FCCVAR_10
#undef FCCVAR_11
#undef FCCVAR_12
#undef FCCVAR_13
#undef FCCVAR_14
#undef FCCVAR_15
#undef FCCVAR_16
#undef FCCVAR_17
#undef FCCVAR_18
#undef FCCVAR_19
#undef FCCVAR_20
#undef FCCVAR_21
#undef FCCVAR_22
#undef FCCVAR_23
#undef FCCVAR_24
#undef FCCVAR_25
#undef FCCVAR_26
#undef FCCVAR_27
#undef FCCVAR_28
#undef FCCVAR_29
#undef FCCVAR_30
#undef FCCVAR_31
#undef FCCVAR_32
#undef FCARG_0
#undef FCARG_1
#undef FCARG_2
#undef FCARG_3
#undef FCARG_4
#undef FCARG_5
#undef FCARG_6
#undef FCARG_7
#undef FCARG_8
#undef FCARG_9
#undef FCARG_10
#undef FCARG_11
#undef FCARG_12
#undef FCARG_13
#undef FCARG_14
#undef FCARG_15
#undef FCARG_16
#undef FCARG_17
#undef FCARG_18
#undef FCARG_19
#undef FCARG_20
#undef FCARG_21
#undef FCARG_22
#undef FCARG_23
#undef FCARG_24
#undef FCARG_25
#undef FCARG_26
#undef FCARG_27
#undef FCARG_28
#undef FCARG_29
#undef FCARG_30
#undef FCARG_31
#undef FCARG_32
}

#define FlCallClosure(...) FlCallClosureFn(FL_HINT_ARGS_HEAD __VA_ARGS__)

static inline CVar FlCallClosure0Fn(State *state, CVar cl_var FL_HINT_PARAMS) {
    if (LIKELY(cl_var.type_ == VAR_CLOSURE)) {
        VarClosure *cl = cl_var.data_.cl;
        void *addr = cl->func_ptr;
        if (LIKELY(addr != NULL && !cl->is_vararg && cl->expected_arg_count == 0 && cl->code_str == ((FAKELUA_JIT_TYPE == 1) ? (const char *) 2 : (const char *) 0))) {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *))(addr))(cl);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
    }
    return FlCallClosureFn(FL_HINT_PASS_HEAD state, cl_var, 0);
}

#define FlCallClosure0(...) FlCallClosure0Fn(__VA_ARGS__ FL_HINT_ARGS)

static inline CVar FlCallClosure1Fn(State *state, CVar cl_var, CVar a0 FL_HINT_PARAMS) {
    if (LIKELY(cl_var.type_ == VAR_CLOSURE)) {
        VarClosure *cl = cl_var.data_.cl;
        void *addr = cl->func_ptr;
        if (LIKELY(addr != NULL && !cl->is_vararg && cl->expected_arg_count == 1 && a0.type_ != VAR_MULTI && cl->code_str == ((FAKELUA_JIT_TYPE == 1) ? (const char *) 2 : (const char *) 0))) {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar))(addr))(cl, a0);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
    }
    return FlCallClosureFn(FL_HINT_PASS_HEAD state, cl_var, 1, a0);
}

#define FlCallClosure1(...) FlCallClosure1Fn(__VA_ARGS__ FL_HINT_ARGS)

static inline CVar FlCallClosure2Fn(State *state, CVar cl_var, CVar a0, CVar a1 FL_HINT_PARAMS) {
    if (LIKELY(cl_var.type_ == VAR_CLOSURE)) {
        VarClosure *cl = cl_var.data_.cl;
        void *addr = cl->func_ptr;
        if (LIKELY(addr != NULL && !cl->is_vararg && cl->expected_arg_count == 2 && a0.type_ != VAR_MULTI && a1.type_ != VAR_MULTI &&
                   cl->code_str == ((FAKELUA_JIT_TYPE == 1) ? (const char *) 2 : (const char *) 0))) {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar, CVar))(addr))(cl, a0, a1);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
    }
    return FlCallClosureFn(FL_HINT_PASS_HEAD state, cl_var, 2, a0, a1);
}

#define FlCallClosure2(...) FlCallClosure2Fn(__VA_ARGS__ FL_HINT_ARGS)

static inline CVar FlCallClosure3Fn(State *state, CVar cl_var, CVar a0, CVar a1, CVar a2 FL_HINT_PARAMS) {
    if (LIKELY(cl_var.type_ == VAR_CLOSURE)) {
        VarClosure *cl = cl_var.data_.cl;
        void *addr = cl->func_ptr;
        if (LIKELY(addr != NULL && !cl->is_vararg && cl->expected_arg_count == 3 && a0.type_ != VAR_MULTI && a1.type_ != VAR_MULTI && a2.type_ != VAR_MULTI &&
                   cl->code_str == ((FAKELUA_JIT_TYPE == 1) ? (const char *) 2 : (const char *) 0))) {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *, CVar, CVar, CVar))(addr))(cl, a0, a1, a2);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
    }
    return FlCallClosureFn(FL_HINT_PASS_HEAD state, cl_var, 3, a0, a1, a2);
}

#define FlCallClosure3(...) FlCallClosure3Fn(__VA_ARGS__ FL_HINT_ARGS)

static inline CVar FlCallNamed0(State *state, const char *name, FlCallCache *cache) {
    if (LIKELY(cache->version == *fl_vm_version)) {
        if (cache->kind == 2 && (cache->is_vararg || cache->expected_args == 0)) {
            return FakeluaCallNativeCached(state, cache->target, 0, NULL);
        }
        if (cache->kind == 1 && !cache->is_vararg && cache->expected_args == 0) {
            FlLuaLoc __fl_saved_loc = *fl_active_loc;
            CVar __fl_ret = ((CVar (*)(VarClosure *))(cache->target))(NULL);
            *fl_active_loc = __fl_saved_loc;
            return __fl_ret;
        }
    }
    return FakeluaCallByNameCached(state, FAKELUA_JIT_TYPE, name, cache, 0);
}

#define FL_DEF_CALL_NAMED(N, PARAMS, ARGS, CHK_MULTI, CTYPES)                                                                                                                                          \
    static inline CVar FlCallNamed##N(State *state, const char *name, FlCallCache *cache, PARAMS) {                                                                                                    \
        if (LIKELY(cache->version == *fl_vm_version && (CHK_MULTI))) {                                                                                                                                 \
            if (cache->kind == 2 && (cache->is_vararg || cache->expected_args == (N))) {                                                                                                               \
                CVar __fl_args[N] = {ARGS};                                                                                                                                                            \
                return FakeluaCallNativeCached(state, cache->target, N, __fl_args);                                                                                                                    \
            }                                                                                                                                                                                          \
            if (cache->kind == 1 && !cache->is_vararg && cache->expected_args == (N)) {                                                                                                                \
                FlLuaLoc __fl_saved_loc = *fl_active_loc;                                                                                                                                              \
                CVar __fl_ret = ((CVar (*)(VarClosure *, CTYPES))(cache->target))(NULL, ARGS);                                                                                                         \
                *fl_active_loc = __fl_saved_loc;                                                                                                                                                       \
                return __fl_ret;                                                    ]=]
local embedded_chunk_4 = [=[                                                                                                                   \
            }                                                                                                                                                                                          \
        }                                                                                                                                                                                              \
        return FakeluaCallByNameCached(state, FAKELUA_JIT_TYPE, name, cache, N, ARGS);                                                                                                                 \
    }

#define FL_COMMA ,
#define FL_P1 CVar a0
#define FL_P2 FL_P1 FL_COMMA CVar a1
#define FL_P3 FL_P2 FL_COMMA CVar a2
#define FL_P4 FL_P3 FL_COMMA CVar a3
#define FL_P5 FL_P4 FL_COMMA CVar a4
#define FL_P6 FL_P5 FL_COMMA CVar a5
#define FL_P7 FL_P6 FL_COMMA CVar a6
#define FL_P8 FL_P7 FL_COMMA CVar a7
#define FL_P9 FL_P8 FL_COMMA CVar a8
#define FL_P10 FL_P9 FL_COMMA CVar a9
#define FL_P11 FL_P10 FL_COMMA CVar a10
#define FL_P12 FL_P11 FL_COMMA CVar a11
#define FL_A1 a0
#define FL_A2 FL_A1 FL_COMMA a1
#define FL_A3 FL_A2 FL_COMMA a2
#define FL_A4 FL_A3 FL_COMMA a3
#define FL_A5 FL_A4 FL_COMMA a4
#define FL_A6 FL_A5 FL_COMMA a5
#define FL_A7 FL_A6 FL_COMMA a6
#define FL_A8 FL_A7 FL_COMMA a7
#define FL_A9 FL_A8 FL_COMMA a8
#define FL_A10 FL_A9 FL_COMMA a9
#define FL_A11 FL_A10 FL_COMMA a10
#define FL_A12 FL_A11 FL_COMMA a11
#define FL_M1 (a0.type_ != VAR_MULTI)
#define FL_M2 FL_M1 && (a1.type_ != VAR_MULTI)
#define FL_M3 FL_M2 && (a2.type_ != VAR_MULTI)
#define FL_M4 FL_M3 && (a3.type_ != VAR_MULTI)
#define FL_M5 FL_M4 && (a4.type_ != VAR_MULTI)
#define FL_M6 FL_M5 && (a5.type_ != VAR_MULTI)
#define FL_M7 FL_M6 && (a6.type_ != VAR_MULTI)
#define FL_M8 FL_M7 && (a7.type_ != VAR_MULTI)
#define FL_M9 FL_M8 && (a8.type_ != VAR_MULTI)
#define FL_M10 FL_M9 && (a9.type_ != VAR_MULTI)
#define FL_M11 FL_M10 && (a10.type_ != VAR_MULTI)
#define FL_M12 FL_M11 && (a11.type_ != VAR_MULTI)
#define FL_T1 CVar
#define FL_T2 FL_T1 FL_COMMA CVar
#define FL_T3 FL_T2 FL_COMMA CVar
#define FL_T4 FL_T3 FL_COMMA CVar
#define FL_T5 FL_T4 FL_COMMA CVar
#define FL_T6 FL_T5 FL_COMMA CVar
#define FL_T7 FL_T6 FL_COMMA CVar
#define FL_T8 FL_T7 FL_COMMA CVar
#define FL_T9 FL_T8 FL_COMMA CVar
#define FL_T10 FL_T9 FL_COMMA CVar
#define FL_T11 FL_T10 FL_COMMA CVar
#define FL_T12 FL_T11 FL_COMMA CVar

FL_DEF_CALL_NAMED(1, FL_P1, FL_A1, FL_M1, FL_T1)
FL_DEF_CALL_NAMED(2, FL_P2, FL_A2, FL_M2, FL_T2)
FL_DEF_CALL_NAMED(3, FL_P3, FL_A3, FL_M3, FL_T3)
FL_DEF_CALL_NAMED(4, FL_P4, FL_A4, FL_M4, FL_T4)
FL_DEF_CALL_NAMED(5, FL_P5, FL_A5, FL_M5, FL_T5)
FL_DEF_CALL_NAMED(6, FL_P6, FL_A6, FL_M6, FL_T6)
FL_DEF_CALL_NAMED(7, FL_P7, FL_A7, FL_M7, FL_T7)
FL_DEF_CALL_NAMED(8, FL_P8, FL_A8, FL_M8, FL_T8)
FL_DEF_CALL_NAMED(9, FL_P9, FL_A9, FL_M9, FL_T9)
FL_DEF_CALL_NAMED(10, FL_P10, FL_A10, FL_M10, FL_T10)
FL_DEF_CALL_NAMED(11, FL_P11, FL_A11, FL_M11, FL_T11)
FL_DEF_CALL_NAMED(12, FL_P12, FL_A12, FL_M12, FL_T12)

#undef FL_DEF_CALL_NAMED
#undef FL_COMMA
#undef FL_P1
#undef FL_P2
#undef FL_P3
#undef FL_P4
#undef FL_P5
#undef FL_P6
#undef FL_P7
#undef FL_P8
#undef FL_P9
#undef FL_P10
#undef FL_P11
#undef FL_P12
#undef FL_A1
#undef FL_A2
#undef FL_A3
#undef FL_A4
#undef FL_A5
#undef FL_A6
#undef FL_A7
#undef FL_A8
#undef FL_A9
#undef FL_A10
#undef FL_A11
#undef FL_A12
#undef FL_M1
#undef FL_M2
#undef FL_M3
#undef FL_M4
#undef FL_M5
#undef FL_M6
#undef FL_M7
#undef FL_M8
#undef FL_M9
#undef FL_M10
#undef FL_M11
#undef FL_M12
#undef FL_T1
#undef FL_T2
#undef FL_T3
#undef FL_T4
#undef FL_T5
#undef FL_T6
#undef FL_T7
#undef FL_T8
#undef FL_T9
#undef FL_T10
#undef FL_T11
#undef FL_T12

static inline bool FlIsTrue(CVar v) {
    return LIKELY(v.type_ != VAR_NIL) && (v.type_ != VAR_BOOL || v.data_.b);
}

static inline uint32_t FlHashString(const char *str, int len) {
    uint32_t hash = 5381;
    int i;
    for (i = 0; i < len; ++i) {
        hash = ((hash << 5) + hash) + (uint8_t) str[i];
    }
    if (hash == 0) {
        hash = 1;
    }
    return hash;
}

#define SET_STRING(v, str, len)                                                                                                                                                                        \
    do {                                                                                                                                                                                               \
        int __len = (len);                                                                                                                                                                             \
        const char *__s_ptr = (str);                                                                                                                                                                   \
        VarString *__vs = (VarString *) FlFastAlloc(_S, sizeof(VarString) + __len, FL_IN_CONST_INIT);                                                                                                  \
        __vs->size_ = __len;                                                                                                                                                                           \
        __vs->hash_ = 0;                                                                                                                                                                               \
        memcpy(__vs->data_, __s_ptr, __len);                                                                                                                                                           \
        (v).type_ = VAR_STRING;                                                                                                                                                                        \
        (v).data_.s = __vs;                                                                                                                                                                            \
    } while (0)

#define SET_TABLE(v)                                                                                                                                                                                   \
    do {                                                                                                                                                                                               \
        VarTable *__t = (VarTable *) FlFastAlloc(_S, sizeof(VarTable), FL_IN_CONST_INIT);                                                                                                              \
        __t->count_ = 0;                                                                                                                                                                               \
        __t->bucket_count_ = 0;                                                                                                                                                                        \
        __t->nodes_ = NULL;                                                                                                                                                                            \
        __t->active_list_ = NULL;                                                                                                                                                                      \
        __t->free_list_idx_ = 0xFFFFFFFF;                                                                                                                                                              \
        __t->spec = NULL;                                                                                                                                                                              \
        __t->spec_get = NULL;                                                                                                                                                                          \
        __t->spec_set = NULL;                                                                                                                                                                          \
        __t->spec_keys = NULL;                                                                                                                                                                         \
        __t->spec_vals = NULL;                                                                                                                                                                         \
        __t->spec_count = 0;                                                                                                                                                                           \
        __t->seq_len_valid_ = 1;                                                                                                                                                                       \
        __t->seq_len_ = 0;                                                                                                                                                                             \
        __t->arr_ = NULL;                                                                                                                                                                              \
        __t->arr_size_ = 0;                                                                                                                                                                            \
        __t->arr_cap_ = 0;                                                                                                                                                                             \
        assert(sizeof(__t->quick_data_) == 8 * sizeof(VarEntry));                                                                                                                                      \
        {                                                                                                                                                                                              \
            int __i;                                                                                                                                                                                   \
            for (__i = 0; __i < 8; ++__i) {                                                                                                                                                            \
                __t->quick_data_[__i].key.type_ = VAR_NIL;                                                                                                                                             \
                __t->quick_data_[__i].val.type_ = VAR_NIL;                                                                                                                                             \
                __t->quick_data_[__i].hash = 0;                                                                                                                                                        \
            }                                                                                                                                                                                          \
        }                                                                                                                                                                                              \
        (v).type_ = VAR_TABLE;                                                                                                                                                                         \
        /* init 中创建 → CONST_FLAG（嵌套表同样走 SET_TABLE，整树只读）；init 后创建 → 可变 */                                                                                                         \
        (v).flag_ = FL_IN_CONST_INIT ? CONST_FLAG : 0;                                                                                                                                                 \
        (v).data_.t = __t;                                                                                                                                                                             \
    } while (0)

#define SET_TABLE_SPEC(v, SpecType, get_fn, set_fn, field_count)                                                                                                                                       \
    do {                                                                                                                                                                                               \
        SET_TABLE(v);                                                                                                                                                                                  \
        SpecType *__sp = (SpecType *) FlFastAlloc(_S, sizeof(SpecType), FL_IN_CONST_INIT);                                                                                                             \
        (v).data_.t->spec = __sp;                                                                                                                                                                      \
        (v).data_.t->spec_get = (get_fn);                                                                                                                                                              \
        (v).data_.t->spec_set = (set_fn);                                                                                                                                                              \
        (v).data_.t->spec_keys = (CVar *) FlFastAlloc(_S, sizeof(CVar) * (field_count), FL_IN_CONST_INIT);                                                                                             \
        (v).data_.t->spec_vals = (CVar *) FlFastAlloc(_S, sizeof(CVar) * (field_count), FL_IN_CONST_INIT);                                                                                             \
        (v).data_.t->spec_count = (field_count);                                                                                                                                                       \
        assert(sizeof(SpecType) == (field_count) * sizeof(CVar));                                                                                                                                      \
    } while (0)

#define FL_SPEC(SpecType, v, field) (((SpecType *) (v).data_.t->spec)->field)
#define FL_SET_SPEC(SpecType, v, field, index, val)                                                                                                                                                    \
    do {                                                                                                                                                                                               \
        CVar __flsv = (val);                                                                                                                                                                           \
        FL_CHECK_CONST_TABLE(v);                                                                                                                                                                       \
        FL_SPEC(SpecType, (v), field) = __flsv;                                                                                                                                                        \
        (v).data_.t->spec_vals[(index)] = __flsv;                                                                                                                                                      \
    } while (0)

#define IsTrue(v, result)                                                                                                                                                     ]=]
local embedded_chunk_5 = [=[                         \
    do {                                                                                                                                                                                               \
        CVar __tv = (v);                                                                                                                                                                               \
        (result) = (LIKELY(__tv.type_ != VAR_NIL) && (__tv.type_ != VAR_BOOL || __tv.data_.b));                                                                                                        \
    } while (0)

static inline int FlCompareIntDouble(int64_t integer, double floating) {
    if (isnan(floating)) return 0;
    if (floating >= 9223372036854775808.0) return -1;
    if (floating < -9223372036854775808.0) return 1;
    int64_t truncated = (int64_t) floating;
    if (integer < truncated) return -1;
    if (integer > truncated) return 1;
    double truncated_as_double = (double) truncated;
    if (floating > truncated_as_double) return -1;
    if (floating < truncated_as_double) return 1;
    return 0;
}

#define FL_INT_FLOAT_EQUAL(i, f) (!isnan((f)) && FlCompareIntDouble((i), (f)) == 0)

#define VarEqual(_fa, _fb, result)                                                                                                                                                                     \
    do {                                                                                                                                                                                               \
        CVar __a = (_fa), __b = (_fb);                                                                                                                                                                 \
        if (__a.type_ != __b.type_) {                                                                                                                                                                  \
            if ((__a.type_ == VAR_STRING || __a.type_ == VAR_STRINGID) && (__b.type_ == VAR_STRING || __b.type_ == VAR_STRINGID)) {                                                                    \
                VarString *__sa = (__a.type_ == VAR_STRING) ? __a.data_.s : (VarString *) __a.data_.i;                                                                                                 \
                VarString *__sb = (__b.type_ == VAR_STRING) ? __b.data_.s : (VarString *) __b.data_.i;                                                                                                 \
                (result) = (__sa == __sb) || (__sa->size_ == __sb->size_ && memcmp(__sa->data_, __sb->data_, __sa->size_) == 0);                                                                       \
            } else if (__a.type_ == VAR_INT && __b.type_ == VAR_FLOAT) {                                                                                                                               \
                (result) = FL_INT_FLOAT_EQUAL(__a.data_.i, __b.data_.f);                                                                                                                               \
            } else if (__a.type_ == VAR_FLOAT && __b.type_ == VAR_INT) {                                                                                                                               \
                (result) = FL_INT_FLOAT_EQUAL(__b.data_.i, __a.data_.f);                                                                                                                               \
            } else {                                                                                                                                                                                   \
                (result) = false;                                                                                                                                                                      \
            }                                                                                                                                                                                          \
            break;                                                                                                                                                                                     \
        }                                                                                                                                                                                              \
        switch (__a.type_) {                                                                                                                                                                           \
            case VAR_NIL:                                                                                                                                                                              \
                (result) = true;                                                                                                                                                                       \
                break;                                                                                                                                                                                 \
            case VAR_BOOL:                                                                                                                                                                             \
                (result) = (__a.data_.b == __b.data_.b);                                                                                                                                               \
                break;                                                                                                                                                                                 \
            case VAR_INT:                                                                                                                                                                              \
                (result) = (__a.data_.i == __b.data_.i);                                                                                                                                               \
                break;                                                                                                                                                                                 \
            case VAR_FLOAT:                                                                                                                                                                            \
                (result) = (__a.data_.f == __b.data_.f);                                                                                                                                               \
                break;                                                                                                                                                                                 \
            case VAR_STRING: {                                                                                                                                                                         \
                if (__a.data_.s == __b.data_.s) {                                                                                                                                                      \
                    (result) = true;                                                                                                                                                                   \
                    break;                                                                                                                                                                             \
                }                                                                                                                                                                                      \
                (result) = (__a.data_.s->size_ == __b.data_.s->size_ && memcmp(__a.data_.s->data_, __b.data_.s->data_, __a.data_.s->size_) == 0);                                                      \
                break;                                                                                                                                                                                 \
            }                                                                                                                                                                                          \
            case VAR_STRINGID: {                                                                                                                                                                       \
                if (__a.data_.i == __b.data_.i) {                                                                                                                                                      \
                    (result) = true;                                                                                                                                                                   \
                    break;                                                                                                                                                                             \
                }                                                                                                                                                                                      \
                VarString *__sa = (VarString *) __a.data_.i;                                                                                                                                           \
                VarString *__sb = (VarString *) __b.data_.i;                                                                                                                                           \
                (result) = (__sa->size_ == __sb->size_ && memcmp(__sa->data_, __sb->data_, __sa->size_) == 0);                                                                                         \
                break;                                                                                                                                                                                 \
            }                                                                                                                                                                                          \
            case VAR_TABLE:                                                                                                                                                                            \
                (result) = (__a.data_.t == __b.data_.t);                                                                                                                                               \
                break;                                                                                                                                                                                 \
            case VAR_CLOSURE:                                                                                                                                                                          \
                (result) = (__a.data_.cl == __b.data_.cl);                                                                                                                                             \
                break;                                                                                                                                                                                 \
            default:                                                                                                                                                                                   \
                (result) = false;                                                                                                                                                                      \
                break;                                                                                                                                                                                 \
        }                                                                                                                                                                                              \
    } while (0)

#define VarHash(v, hash)                                                                                                                                                                               \
    do {                                                                                                                                                                                               \
        CVar __v = (v);                                                                                                                                                                                \
        switch (__v.type_) {                                                                                                                                                                           \
            case VAR_NIL:                                                                                                                                                                              \
                (hash) = 0;                                                                                                                                                                            \
                break;                                                                                                                                                                                 \
            case VAR_BOOL:                                                                                                                                                                             \
                (hash) = (__v.data_.b ? 1 : 0);                                                                                                                                                        \
                break;                                                                                                                                                                                 \
            case VAR_INT:                                                                                                                                                                              \
                (hash) = (uint32_t) (__v.data_.i ^ (__v.data_.i >> 32));                                                                                                                               \
                break;                                                                                                                                                                                 \
            case VAR_FLOAT: {                                                                                                                                                                          \
                union {                                                                                                                                                                                \
                    double __d;                                                                                                                                                                        \
                    uint64_t __u;                                                                                                                                                                      \
                } __fu;                            ]=]
local embedded_chunk_6 = [=[                                                                                                                                                    \
                __fu.__d = __v.data_.f;                                                                                                                                                                \
                (hash) = (uint32_t) (__fu.__u ^ (__fu.__u >> 32));                                                                                                                                     \
                break;                                                                                                                                                                                 \
            }                                                                                                                                                                                          \
            case VAR_STRING: {                                                                                                                                                                         \
                if (__v.data_.s->hash_ == 0) {                                                                                                                                                         \
                    __v.data_.s->hash_ = FlHashString(__v.data_.s->data_, __v.data_.s->size_);                                                                                                         \
                }                                                                                                                                                                                      \
                (hash) = __v.data_.s->hash_;                                                                                                                                                           \
                break;                                                                                                                                                                                 \
            }                                                                                                                                                                                          \
            case VAR_STRINGID: {                                                                                                                                                                       \
                VarString *__vs = (VarString *) __v.data_.i;                                                                                                                                           \
                if (__vs->hash_ == 0) {                                                                                                                                                                \
                    __vs->hash_ = FlHashString(__vs->data_, __vs->size_);                                                                                                                              \
                }                                                                                                                                                                                      \
                (hash) = __vs->hash_;                                                                                                                                                                  \
                break;                                                                                                                                                                                 \
            }                                                                                                                                                                                          \
            case VAR_TABLE:                                                                                                                                                                            \
                (hash) = (uint32_t) ((uintptr_t) __v.data_.t ^ ((uintptr_t) __v.data_.t >> 32));                                                                                                       \
                break;                                                                                                                                                                                 \
            case VAR_CLOSURE:                                                                                                                                                                          \
                (hash) = (uint32_t) ((uintptr_t) __v.data_.cl ^ ((uintptr_t) __v.data_.cl >> 32));                                                                                                     \
                break;                                                                                                                                                                                 \
            default:                                                                                                                                                                                   \
                (hash) = 0;                                                                                                                                                                            \
                break;                                                                                                                                                                                 \
        }                                                                                                                                                                                              \
    } while (0)

static inline CVar FlGetTableFn(CVar t, CVar k FL_HINT_PARAMS) {
    k = NORMALIZE_TABLE_KEY(k);
    if (UNLIKELY(t.type_ != VAR_TABLE)) {
        FL_RAISE_HINT(_S, "attempt to index a non-table value");
    }
    if (UNLIKELY(k.type_ == VAR_NIL)) {
        FL_RAISE_HINT(_S, "table index is nil");
    }
    if (UNLIKELY(k.type_ == VAR_FLOAT && isnan(k.data_.f))) {
        FL_RAISE_HINT(_S, "table index is NaN");
    }
    VarTable *tbl = t.data_.t;
    if (tbl->spec_get) {
        bool __finish = false;
        CVar __r = tbl->spec_get(tbl, k, &__finish);
        if (__finish) return __r;
    }
    if (k.type_ == VAR_INT && (uint64_t) k.data_.i - 1 < (uint64_t) tbl->arr_size_) {
        return tbl->arr_[k.data_.i - 1];
    }
    if (UNLIKELY(tbl->count_ == 0)) {
        return (CVar) {VAR_NIL};
    }
    uint32_t h;
    VarHash(k, h);
    if (LIKELY(tbl->bucket_count_ == 0)) {
        bool __eq;
        if (tbl->quick_data_[0].hash == h) {
            VarEqual(tbl->quick_data_[0].key, k, __eq);
            if (__eq) {
                return tbl->quick_data_[0].val;
            }
        }
        if (tbl->count_ > 1 && tbl->quick_data_[1].hash == h) {
            VarEqual(tbl->quick_data_[1].key, k, __eq);
            if (__eq) {
                return tbl->quick_data_[1].val;
            }
        }
        if (tbl->count_ > 2 && tbl->quick_data_[2].hash == h) {
            VarEqual(tbl->quick_data_[2].key, k, __eq);
            if (__eq) {
                return tbl->quick_data_[2].val;
            }
        }
        if (tbl->count_ > 3 && tbl->quick_data_[3].hash == h) {
            VarEqual(tbl->quick_data_[3].key, k, __eq);
            if (__eq) {
                return tbl->quick_data_[3].val;
            }
        }
        if (tbl->count_ > 4 && tbl->quick_data_[4].hash == h) {
            VarEqual(tbl->quick_data_[4].key, k, __eq);
            if (__eq) {
                return tbl->quick_data_[4].val;
            }
        }
        if (tbl->count_ > 5 && tbl->quick_data_[5].hash == h) {
            VarEqual(tbl->quick_data_[5].key, k, __eq);
            if (__eq) {
                return tbl->quick_data_[5].val;
            }
        }
        if (tbl->count_ > 6 && tbl->quick_data_[6].hash == h) {
            VarEqual(tbl->quick_data_[6].key, k, __eq);
            if (__eq) {
                return tbl->quick_data_[6].val;
            }
        }
        if (tbl->count_ > 7 && tbl->quick_data_[7].hash == h) {
            VarEqual(tbl->quick_data_[7].key, k, __eq);
            if (__eq) {
                return tbl->quick_data_[7].val;
            }
        }
    } else {
        uint32_t mask = tbl->bucket_count_ - 1;
        uint32_t idx = h & mask;
        TableNode *curr = &tbl->nodes_[idx];
        if (UNLIKELY(curr->entry.key.type_ == VAR_NIL)) {
            return (CVar) {VAR_NIL};
        }
        while (1) {
            if (curr->entry.hash == h) {
                bool __eq;
                VarEqual(curr->entry.key, k, __eq);
                if (__eq) {
                    return curr->entry.val;
                }
            }
            uint32_t next = curr->next;
            if (next == 0xFFFFFFFF) {
                break;
            }
            curr = &tbl->nodes_[next];
        }
    }
    return (CVar) {VAR_NIL};
}

#define FlGetTable(...) FlGetTableFn(__VA_ARGS__ FL_HINT_ARGS)

static inline uint32_t NextPowerOfTwo(uint32_t v) {
    v--;
    v |= v >> 1;
    v |= v >> 2;
    v |= v >> 4;
    v |= v >> 8;
    v |= v >> 16;
    v++;
    return v;
}

static inline bool FlTableInsertRaw(VarTable *tbl, CVar key, CVar val, uint32_t hash) {
    uint32_t mask = tbl->bucket_count_ - 1;
    uint32_t total_nodes = tbl->bucket_count_ + tbl->bucket_count_ / 2;
    assert(tbl->count_ < total_nodes);
    uint32_t idx = hash & mask;
    TableNode *main_node = &tbl->nodes_[idx];
    if (LIKELY(main_node->entry.key.type_ == VAR_NIL)) {
        main_node->entry.key = key;
        main_node->entry.val = val;
        main_node->entry.hash = hash;
        main_node->next = 0xFFFFFFFF;
        main_node->active_pos = tbl->count_;
        tbl->active_list_[tbl->count_] = idx;
        tbl->count_++;
        return true;
    }
    uint32_t curr_idx = idx;
    while (1) {
        TableNode *curr = &tbl->nodes_[curr_idx];
        if (curr->entry.hash == hash) {
            bool __eq;
            VarEqual(curr->entry.key, key, __eq);
            if (__eq) {
                curr->entry.val = val;
                return true;
            }
        }
        if (curr->next == 0xFFFFFFFF) {
            break;
        }
        curr_idx = curr->next;
    }
    if (UNLIKELY(tbl->free_list_idx_ == 0xFFFFFFFF)) {
        return false;
    }
    uint32_t new_node_idx = tbl->free_list_idx_;
    TableNode *new_node = &tbl->nodes_[new_node_idx];
    tbl->free_list_idx_ = new_node->next;
    new_node->entry.key = key;
    new_node->entry.val = val;
    new_node->entry.hash = hash;
    new_node->next = main_node->next;
    main_node->next = new_node_idx;
    new_node->active_pos = tbl->count_;
    tbl->active_list_[tbl->count_] = new_node_idx;
    tbl->count_++;
    return true;
}

static inline void FlTableRehash(VarTable *tbl) {
    uint32_t old_count = tbl->count_;
    uint32_t old_bucket_count = tbl->bucket_count_;
    TableNode *old_nodes = tbl->nodes_;
    uint32_t new_bucket_count = NextPowerOfTwo(old_count + 1);
    if (new_bucket_count <= old_bucket_count) {
        new_bucket_count = old_bucket_count * 2;
    }
    while (1) {
        uint32_t overflow_count = new_bucket_count / 2;
        uint32_t total_nodes = new_bucket_count + overflow_count;
        size_t nodes_size = total_nodes * sizeof(TableNode);
        size_t active_list_size = total_nodes * sizeof(uint32_t);
        char *buffer = (char *) FlFastAlloc(_S, nodes_size + active_list_size, FL_IN_CONST_INIT);
        TableNode *new_nodes = (TableNode *) buffer;
        uint32_t *new_active_list = (uint32_t *) (buffer + nodes_size);
        {
            uint32_t i;
            for (i = 0; i < total_nodes; ++i) {
                new_nodes[i].entry.key.type_ = VAR_NIL;
                new_nodes[i].next = 0xFFFFFFFF;
                new_nodes[i].active_pos = 0xFFFFFFFF;
            }
        }
        TableNode *prev_nodes = tbl->nodes_;
        uint32_t *prev_active_list = tbl->active_list_;
        uint32_t prev_bucket_count = tbl->bucket_count_;
        uint32_t prev_count = tbl->count_;
        uint32_t prev_free_list_idx = tbl->free_list_idx_;
        tbl->nodes_ = new_nodes;
        tbl->active_list_ = new_active_list;
        tbl->bucket_count_ = new_bucket_count;
        tbl->count_ = 0;
        if (LIKELY(overflow_count > 0)) {
            {
                uint32_t i;
                for (i = 0; i < overflow_count - 1; ++i) {
                    tbl->nodes_[new_bucket_count + i].next = new_bucket_count + i + 1;
                }
            }
            tbl->nodes_[new_bucket_count + overflow_count - 1].next = 0xFFFFFFFF;
            tbl->free_list_idx_ = new_bucket_count;
        } else {
            tbl->free_list_idx_ = 0xFFFFFFFF;
        }
        bool success = true;
        if (LIKELY(old_bucket_count == 0)) {
            {
                uint32_t i;
                for (i = 0; i < old_count; ++i) {
                    if (!FlTableInsertRaw(tbl, tbl->quick_data_[i].key, tbl->quick_data_[i].val, tbl->quick_data_[i].hash)) {
                        success = false;
                        break;
                    }
                }
            }
        } else {
            {
                uint32_t i;
                for (i = 0; i < old_bucket_count; ++i) {
                    uint32_t curr_idx = i;
                    while (curr_idx != 0xFFFFFFFF) {
                        TableNode *old_node = &old_nodes[curr_idx];
                        if (LIKELY(old_node->entry.key.type_ != VAR_NIL)) {
                            if (!FlTableInsertRaw(tbl, old_node->entry.key, old_node->entry.val, old_node->entry.hash)) {
                                success = false;
                                break;
                            }
                        }
                        curr_idx = old_node->next;
                    }
                    if (!success) {
                        break;
                    }
                }
            }
        }
        if (LIKELY(success)) {
            break;
        } else {
            tbl->nodes_ = prev_nodes;
            tbl->active_list_ = prev_active_list;
            tbl->bucket_count_ = prev_bucket_count;
            tbl->count_ = prev_count;
            tbl->free_list_idx_ = prev_free_list_idx;
            new_bucket_count *= 2;
        }
    }
}

static inline bool FlArrResizeInsert(VarTable *tbl, CVar k, CVar v);

static inline void FlHashSet(VarTable *tbl, CVar k, CVar v) {
    uint32_t h;
    VarHash(k, h);
    if (UNLIKELY(v.type_ == VAR_NIL)) {
        if (UNLIKELY(tbl->count_ == 0)) {
            return;
        }
        if (LIKELY(tbl->bucket_count_ == 0)) {
            bool __eq;
            if (tbl->quick_data_[0].hash == h) {
                VarEqual(tbl->quick_data_[0].key, k, __eq);
                if (__eq) {
                    if (tbl->count_ > 1) {
                        tbl->quick_data_[0] = tbl->quick_data_[tbl->count_ - 1];
                    }
                    tbl->count_--;
                    return;
                }
            }
            if (tbl->count_ > 1 && tbl->quick_data_[1].hash == h) {
                VarEqual(tbl->quick_data_[1].key, k, __eq);
                if (__eq) {
                    if (tbl->count_ > 2) {
                        tbl->quick_data_[1] = tbl->quick_data_[tbl->count_ - 1];
                    }
                    tbl->count_--;
                    return;
                }
            }
            if (tbl->count_ > 2 && tbl->quick_data_[2].hash == h) {
                VarEqual(tbl->quick_data_[2].key, k, __eq);
                if (__eq) {
                    if (tbl->count_ > 3) {
                        tbl->quick_data_[2] = tbl->quick_data_[tbl->count_ - 1];
                    }
                    tbl->count_--;
                    return;
                }
            }
            if (tbl->count_ > 3 && tbl->quick_data_[3].hash == h) {
                VarEqual(tbl->quick_data_[3].key, k, __e]=]
local embedded_chunk_7 = [=[q);
                if (__eq) {
                    if (tbl->count_ > 4) {
                        tbl->quick_data_[3] = tbl->quick_data_[tbl->count_ - 1];
                    }
                    tbl->count_--;
                    return;
                }
            }
            if (tbl->count_ > 4 && tbl->quick_data_[4].hash == h) {
                VarEqual(tbl->quick_data_[4].key, k, __eq);
                if (__eq) {
                    if (tbl->count_ > 5) {
                        tbl->quick_data_[4] = tbl->quick_data_[tbl->count_ - 1];
                    }
                    tbl->count_--;
                    return;
                }
            }
            if (tbl->count_ > 5 && tbl->quick_data_[5].hash == h) {
                VarEqual(tbl->quick_data_[5].key, k, __eq);
                if (__eq) {
                    if (tbl->count_ > 6) {
                        tbl->quick_data_[5] = tbl->quick_data_[tbl->count_ - 1];
                    }
                    tbl->count_--;
                    return;
                }
            }
            if (tbl->count_ > 6 && tbl->quick_data_[6].hash == h) {
                VarEqual(tbl->quick_data_[6].key, k, __eq);
                if (__eq) {
                    if (tbl->count_ > 7) {
                        tbl->quick_data_[6] = tbl->quick_data_[tbl->count_ - 1];
                    }
                    tbl->count_--;
                    return;
                }
            }
            if (tbl->count_ > 7 && tbl->quick_data_[7].hash == h) {
                VarEqual(tbl->quick_data_[7].key, k, __eq);
                if (__eq) {
                    tbl->count_--;
                    return;
                }
            }
        } else {
            uint32_t mask = tbl->bucket_count_ - 1;
            uint32_t idx = h & mask;
            TableNode *curr = &tbl->nodes_[idx];
            if (UNLIKELY(curr->entry.key.type_ == VAR_NIL)) {
                return;
            }
            {
                bool __eq;
                VarEqual(curr->entry.key, k, __eq);
                if (curr->entry.hash == h && __eq) {
                    if (curr->next != 0xFFFFFFFF) {
                        uint32_t next_idx = curr->next;
                        TableNode *next_node = &tbl->nodes_[next_idx];
                        uint32_t pos = next_node->active_pos;
                        uint32_t last_node_idx = tbl->active_list_[tbl->count_ - 1];
                        if (next_idx != last_node_idx) {
                            tbl->active_list_[pos] = last_node_idx;
                            tbl->nodes_[last_node_idx].active_pos = pos;
                        }
                        next_node->active_pos = 0xFFFFFFFF;
                        curr->entry = next_node->entry;
                        curr->next = next_node->next;
                        next_node->next = tbl->free_list_idx_;
                        tbl->free_list_idx_ = next_idx;
                    } else {
                        uint32_t pos = curr->active_pos;
                        uint32_t last_node_idx = tbl->active_list_[tbl->count_ - 1];
                        if (idx != last_node_idx) {
                            tbl->active_list_[pos] = last_node_idx;
                            tbl->nodes_[last_node_idx].active_pos = pos;
                        }
                        curr->active_pos = 0xFFFFFFFF;
                        curr->entry.key.type_ = VAR_NIL;
                    }
                    tbl->count_--;
                    return;
                }
            }
            uint32_t prev_idx = idx;
            uint32_t curr_idx = curr->next;
            while (curr_idx != 0xFFFFFFFF) {
                TableNode *node = &tbl->nodes_[curr_idx];
                {
                    bool __eq;
                    VarEqual(node->entry.key, k, __eq);
                    if (node->entry.hash == h && __eq) {
                        uint32_t pos = node->active_pos;
                        uint32_t last_node_idx = tbl->active_list_[tbl->count_ - 1];
                        if (curr_idx != last_node_idx) {
                            tbl->active_list_[pos] = last_node_idx;
                            tbl->nodes_[last_node_idx].active_pos = pos;
                        }
                        node->active_pos = 0xFFFFFFFF;
                        tbl->nodes_[prev_idx].next = node->next;
                        node->next = tbl->free_list_idx_;
                        tbl->free_list_idx_ = curr_idx;
                        tbl->count_--;
                        return;
                    }
                }
                prev_idx = curr_idx;
                curr_idx = node->next;
            }
        }
        return;
    }
    if (LIKELY(tbl->bucket_count_ == 0)) {
        bool __eq;
        if (tbl->count_ > 0 && tbl->quick_data_[0].hash == h) {
            VarEqual(tbl->quick_data_[0].key, k, __eq);
            if (__eq) {
                tbl->quick_data_[0].val = v;
                return;
            }
        }
        if (tbl->count_ > 1 && tbl->quick_data_[1].hash == h) {
            VarEqual(tbl->quick_data_[1].key, k, __eq);
            if (__eq) {
                tbl->quick_data_[1].val = v;
                return;
            }
        }
        if (tbl->count_ > 2 && tbl->quick_data_[2].hash == h) {
            VarEqual(tbl->quick_data_[2].key, k, __eq);
            if (__eq) {
                tbl->quick_data_[2].val = v;
                return;
            }
        }
        if (tbl->count_ > 3 && tbl->quick_data_[3].hash == h) {
            VarEqual(tbl->quick_data_[3].key, k, __eq);
            if (__eq) {
                tbl->quick_data_[3].val = v;
                return;
            }
        }
        if (tbl->count_ > 4 && tbl->quick_data_[4].hash == h) {
            VarEqual(tbl->quick_data_[4].key, k, __eq);
            if (__eq) {
                tbl->quick_data_[4].val = v;
                return;
            }
        }
        if (tbl->count_ > 5 && tbl->quick_data_[5].hash == h) {
            VarEqual(tbl->quick_data_[5].key, k, __eq);
            if (__eq) {
                tbl->quick_data_[5].val = v;
                return;
            }
        }
        if (tbl->count_ > 6 && tbl->quick_data_[6].hash == h) {
            VarEqual(tbl->quick_data_[6].key, k, __eq);
            if (__eq) {
                tbl->quick_data_[6].val = v;
                return;
            }
        }
        if (tbl->count_ > 7 && tbl->quick_data_[7].hash == h) {
            VarEqual(tbl->quick_data_[7].key, k, __eq);
            if (__eq) {
                tbl->quick_data_[7].val = v;
                return;
            }
        }
        if (tbl->count_ < 8) {
            tbl->quick_data_[tbl->count_].key = k;
            tbl->quick_data_[tbl->count_].val = v;
            tbl->quick_data_[tbl->count_].hash = h;
            tbl->count_++;
            return;
        }
        if (k.type_ == VAR_INT && FlArrResizeInsert(tbl, k, v)) {
            return;
        }
        FlTableRehash(tbl);
    }
    if (UNLIKELY(tbl->count_ >= tbl->bucket_count_ || tbl->free_list_idx_ == 0xFFFFFFFF)) {
        if (k.type_ == VAR_INT && FlArrResizeInsert(tbl, k, v)) {
            return;
        }
        FlTableRehash(tbl);
    }
    FlTableInsertRaw(tbl, k, v, h);
}

static inline CVar FlHashGetInt(VarTable *tbl, int64_t k) {
    if (UNLIKELY(tbl->count_ == 0)) {
        return (CVar) {VAR_NIL};
    }
    uint32_t h = (uint32_t) (k ^ (k >> 32));
    if (LIKELY(tbl->bucket_count_ == 0)) {
        for (uint32_t i = 0; i < tbl->count_; ++i) {
            if (tbl->quick_data_[i].hash == h && tbl->quick_data_[i].key.type_ == VAR_INT && tbl->quick_data_[i].key.data_.i == k) {
                return tbl->quick_data_[i].val;
            }
        }
    } else {
        uint32_t mask = tbl->bucket_count_ - 1;
        uint32_t idx = h & mask;
        TableNode *curr = &tbl->nodes_[idx];
        if (UNLIKELY(curr->entry.key.type_ == VAR_NIL)) {
            return (CVar) {VAR_NIL};
        }
        while (1) {
            if (curr->entry.hash == h && curr->entry.key.type_ == VAR_INT && curr->entry.key.data_.i == k) {
                return curr->entry.val;
            }
            uint32_t next = curr->next;
            if (next == 0xFFFFFFFF) {
                break;
            }
            curr = &tbl->nodes_[next];
        }
    }
    return (CVar) {VAR_NIL};
}

__attribute__((noinline)) static void FlArrGrow(VarTable *tbl) {
    uint32_t cap = tbl->arr_cap_ ? tbl->arr_cap_ * 2 : 4;
    CVar *na = (CVar *) FlFastAlloc(_S, (size_t) cap * sizeof(CVar), FL_IN_CONST_INIT);
    if (tbl->arr_size_ > 0) {
        memcpy(na, tbl->arr_, (size_t) tbl->arr_size_ * sizeof(CVar));
    }
    tbl->arr_ = na;
    tbl->arr_cap_ = cap;
}

/* 数组末尾追加后，把哈希部分中紧随其后的整数键迁入数组，维持「哈希不含 [1, arr_size_+1]」。*/
__attribute__((noinline)) static void FlArrMigrate(VarTable *tbl) {
    while (tbl->count_ != 0) {
        int64_t nk = (int64_t) tbl->arr_size_ + 1;
        CVar hv = FlHashGetInt(tbl, nk);
        if (hv.type_ == VAR_NIL) {
            break;
        }
        CVar key;
        key.type_ = VAR_INT;
        key.flag_ = 0;
        key.data_.i = nk;
        FlHashSet(tbl, key, (CVar) {VAR_NIL});
        if (UNLIKELY(tbl->arr_size_ == tbl->arr_cap_)) {
            FlArrGrow(tbl);
        }
        tbl->arr_[tbl->arr_size_++] = hv;
    }
}

/* 整数键写入的数组部分快路径。返回 true 表示已处理。*/
static inline bool FlArrSetInt(VarTable *tbl, int64_t k, CVar v) {
    uint64_t idx = (uint64_t) k - 1;
    if (LIKELY(idx < (uint64_t) tbl->arr_size_)) {
        tbl->arr_[idx] = v;
        return true;
    }
    if (idx == (uint64_t) tbl->arr_size_ && v.type_ != VAR_NIL && !tbl->spec_set) {
        if (UNLIKELY(tbl->arr_size_ == tbl->arr_cap_)) {
            FlArrGrow(tbl);
        }
        tbl->arr_[tbl->arr_size_++] = v;
        if (UNLIKELY(tbl->count_ != 0)) {
            FlArrMigrate(tbl);
        }
        return true;
    }
    return false;
}

/* 哈希部分写满、即将为整数键 nk 扩容前，按 Lua 的 computesizes 规则判断是否应把整数键迁入数组：
   选取最大的 2^i，使 1..2^i 内的整数键数量超过 2^i 的一半。返回 true 表示数组已扩大。 */
__attribute__((noinline)) static bool FlArrTryResize(VarTable *tbl, int64_t nk) {
    uint32_t nums[32];
    uint64_t total = 0;
    uint32_t i;
    memset(nums, 0, sizeof(nums));
#define FL_COUNT_INT_KEY(kk)                                                                                                                                                                           \
    do {                                                                                                                                                                                               \
        int64_t __ck = (kk);                                                                                                                                                                           \
        if (__ck >= 1 && __ck <= (1LL << 30)) {                                                                                                                                                        \
            nums[__ck == 1 ? 0 : 64 - __builtin_clzll((uint64_t) __ck - 1)]++;                                                                                                                         \
            total++;                                                                                                                                                                                   \
        }                                                                                                                                                                                              \
    } while (0)
    for (i = 0; i < tbl->arr_size_; ++i) {
        if (tbl->arr_[i].type_ != VAR_NIL) {
            FL_COUNT_INT_KEY((int64_t) i + 1);
        }
    }
    if (tbl->bucket_count_ == 0) {
        for (i = 0; i < tbl->count_; ++i) {
            if (tbl->quick_data_[i].key.type_ == VAR_INT) {
                FL_COUNT_INT_KEY(tbl->quick_data_[i].key.data_.i);
            }
        }
    } else {
        for (i = 0; i < tbl->count_; ++i) {
            VarEntry *e = &tbl->nodes_[tbl->active_list_[i]].entry;
            if (e->key.type_ == VAR_INT) {
                FL_COUNT_INT_KEY(e->key.data_.i);
            }
        }
    }
    FL_COUNT_INT_KEY(nk);
#undef FL_COUNT_INT_KEY
    uint64_t a = 0, optimal = 0, two = 1;
    for (i = 0; i < 31 && total > two / 2; ++i, two <<= 1) {
        a += nums[i];
        if (a > two / 2) {
            optimal = two;
        }
    }
    if (optimal <= (uint64_t) tbl->arr_size_) {
        return false;
    }
    {
        uint32_t old_size = tbl->arr_size_;
        CVar *na = (CVar *) FlFastAlloc(_S, (size_t) optimal * sizeof(CVar), FL_IN_CONST_INIT);
        if (old_size > 0) {
            memcpy(na, tbl->arr_, (size_t) old_size * sizeof(CVar));
        }
        memset(na + old_size, 0, (size_t) (optimal - old_size) * sizeof(CVar));
        tbl->arr_ = na;
        tbl->arr_cap_ = (uint32_t) optimal;
        tbl->arr_size_ = (uint32_t) optimal;
        if (tbl->count_ != 0) {
            uint64_t j;
            for (j = old_size + 1; j <= optimal && tbl->count_ != 0; ++j) {
                CVar hv = FlHashGetInt(tbl, (int64_t) j);
                if (hv.type_ == VAR_NIL) {
                    continue;
                }
                CVar key;
                key.type_ = VAR_INT;
                key.flag_ = 0;
                key.data_.i = (int64_t) j;
                FlHashSet(tbl, key, (CVar) {VAR_NIL});
                tbl->arr_[j - 1] = hv;
            }
            FlArrMigrate(tbl);
        }
    }
    return true;
}

/* 整数键 k 要插入已写满的哈希部分前调用；返回 true 表示 k 已写入数组或哈希空位，调用方直接返回。*/
static inline bool FlArrResizeInsert(VarTable *tbl, CVar k, CVar v) {
    if (k.type_ != VAR_INT || tbl->spec_set) {
        return false;
    }
    if (!FlArrTryResize(tbl, k.data_.i)) {
        return false;
    }
    if (FlArrSetInt(tbl, k.data_.i, v)) {
        return true;
    }
    uint32_t h = (uint32_t) (k.data_.i ^ (k.data_.i >> 32));
    if (tbl->bucket_count_ == 0) {
        if (tbl->count_ < 8) {
            tbl->quick_data_[tbl->count_].key = k;
            tbl->quick_data_[tbl->count_].val = v;
            tbl->quick_data_[tbl->count_].hash = h;
            tbl->count_++;
            return true;
        }
    } else {
        if (tbl->count_ < tbl->bucket_count_ && tbl->free_list_idx_ != 0xFFFFFFFF) {
            FlTableInsertRaw(tbl, k, v, h);
            return true;
        }
    }
    return false;
}

static inline void FlSetTableImpl(CVar t, CVar k, CVar v FL_HINT_PARAMS) {
    k = NORMALIZE_TABLE_KEY(k);
    if (UNLIKELY(t.type_ != VAR_TABLE)) {
        FL_RAISE_HINT(_S, "attempt to index a non-table value");
    }
    FL_CHECK_CONST_TABLE_HINT(t);
    if (UNLIKELY(k.type_ == VAR_NIL)) {
        FL_RAISE_HINT(_S, "table index is nil");
    }
    if (UNLIKELY(k.type_ == VAR_FLOAT && isnan(k.data_.f))) {
        FL_RAISE_HINT(_S, "table index is NaN");
    }
    VarTable *tbl = t.data_.t;
    if (UNLIKELY(tbl->spec_set)) {
        bool __finish = false;
        tbl->spec_set(tbl, k, v, &__finish);
        if (__finish) return;
    }
    if (k.type_ == VAR_INT && FlArrSetInt(tbl, k.data_.i, v)) {
        return;
    }
    FlHashSet(tbl, k, v);
}

static inline void FlSetTableFn(CVar t, CVar k, CVar v FL_HINT_PARAMS) {
    k = NORMALIZE_TABLE_KEY(k);
    FlSetTableImpl(t, k, v FL_HINT_PASS);
    if (LIKELY(t.type_ == VAR_TABLE)) {
        if (k.type_ == VAR_INT) {
            FlSeqNoteIntSet(t.data_.t, k.data_.i, v.type_ == VAR_NIL);
        }
    }
}

#define FlSetTable(...) FlSetTableFn(__VA_ARGS__ FL_HINT_ARGS)

static inline CVar FlGetTableIntFn(CVar t, int64_t k FL_HINT_PARAMS) {
    if (UNLIKELY(t.type_ != VAR_TABLE)) {
        FL_RAISE_HINT(_S, "attempt to index a non-table value");
    }
    VarTable *tbl = t.data_.t;
    if (LIKELY((uint64_t) k - 1 < (uint64_t) tbl->arr_size_)) {
        return tbl]=]
local embedded_chunk_8 = [=[->arr_[k - 1];
    }
    if (UNLIKELY(tbl->spec_get)) {
        CVar key_cvar;
        key_cvar.type_ = VAR_INT;
        key_cvar.flag_ = 0;
        key_cvar.data_.i = k;
        bool __finish = false;
        CVar __r = tbl->spec_get(tbl, key_cvar, &__finish);
        if (__finish) return __r;
    }
    return FlHashGetInt(tbl, k);
}

#define FlGetTableInt(...) FlGetTableIntFn(__VA_ARGS__ FL_HINT_ARGS)

static inline void FlSetTableIntImpl(CVar t, int64_t k, CVar v FL_HINT_PARAMS) {
    if (UNLIKELY(t.type_ != VAR_TABLE)) {
        FL_RAISE_HINT(_S, "attempt to index a non-table value");
    }
    FL_CHECK_CONST_TABLE_HINT(t);
    VarTable *tbl = t.data_.t;
    if (UNLIKELY(tbl->spec_set)) {
        CVar key_cvar;
        key_cvar.type_ = VAR_INT;
        key_cvar.flag_ = 0;
        key_cvar.data_.i = k;
        bool __finish = false;
        tbl->spec_set(tbl, key_cvar, v, &__finish);
        if (__finish) return;
    }
    if (FlArrSetInt(tbl, k, v)) {
        return;
    }
    uint32_t h = (uint32_t) (k ^ (k >> 32));
    CVar key_cvar;
    key_cvar.type_ = VAR_INT;
    key_cvar.flag_ = 0;
    key_cvar.data_.i = k;
    if (UNLIKELY(v.type_ == VAR_NIL)) {
        FlHashSet(tbl, key_cvar, v);
        return;
    }
    if (LIKELY(tbl->bucket_count_ == 0)) {
        for (uint32_t i = 0; i < tbl->count_; ++i) {
            if (tbl->quick_data_[i].hash == h && tbl->quick_data_[i].key.type_ == VAR_INT && tbl->quick_data_[i].key.data_.i == k) {
                tbl->quick_data_[i].val = v;
                return;
            }
        }
        if (tbl->count_ < 8) {
            tbl->quick_data_[tbl->count_].key = key_cvar;
            tbl->quick_data_[tbl->count_].val = v;
            tbl->quick_data_[tbl->count_].hash = h;
            tbl->count_++;
            return;
        }
        if (FlArrResizeInsert(tbl, key_cvar, v)) {
            return;
        }
        FlTableRehash(tbl);
    }
    if (UNLIKELY(tbl->count_ >= tbl->bucket_count_ || tbl->free_list_idx_ == 0xFFFFFFFF)) {
        if (FlArrResizeInsert(tbl, key_cvar, v)) {
            return;
        }
        FlTableRehash(tbl);
    }
    FlTableInsertRaw(tbl, key_cvar, v, h);
}

static inline void FlSetTableIntFn(CVar t, int64_t k, CVar v FL_HINT_PARAMS) {
    if (LIKELY(t.type_ == VAR_TABLE && (!(t.flag_ & CONST_FLAG) || FL_IN_CONST_INIT))) {
        VarTable *tbl = t.data_.t;
        uint64_t idx = (uint64_t) k - 1;
        /* 新旧值都非 nil 时序列长度不变，可跳过缓存维护。*/
        if (LIKELY(idx < (uint64_t) tbl->arr_size_ && v.type_ != VAR_NIL && tbl->arr_[idx].type_ != VAR_NIL)) {
            tbl->arr_[idx] = v;
            return;
        }
    }
    FlSetTableIntImpl(t, k, v FL_HINT_PASS);
    if (LIKELY(t.type_ == VAR_TABLE)) {
        FlSeqNoteIntSet(t.data_.t, k, v.type_ == VAR_NIL);
    }
}

#define FlSetTableInt(...) FlSetTableIntFn(__VA_ARGS__ FL_HINT_ARGS)

static inline void FlSetTableInt_IntFn(CVar t, int64_t k, int64_t v FL_HINT_PARAMS) {
    if (LIKELY(t.type_ == VAR_TABLE && (!(t.flag_ & CONST_FLAG) || FL_IN_CONST_INIT))) {
        VarTable *tbl = t.data_.t;
        uint64_t idx = (uint64_t) k - 1;
        if (LIKELY(idx < (uint64_t) tbl->arr_size_ && tbl->arr_[idx].type_ != VAR_NIL)) {
            tbl->arr_[idx].type_ = VAR_INT;
            tbl->arr_[idx].flag_ = 0;
            tbl->arr_[idx].data_.i = v;
            return;
        }
    }
    CVar cv;
    cv.type_ = VAR_INT;
    cv.flag_ = 0;
    cv.data_.i = v;
    FlSetTableIntImpl(t, k, cv FL_HINT_PASS);
    if (LIKELY(t.type_ == VAR_TABLE)) {
        FlSeqNoteIntSet(t.data_.t, k, false);
    }
}

#define FlSetTableInt_Int(...) FlSetTableInt_IntFn(__VA_ARGS__ FL_HINT_ARGS)

static inline void FlSetTableInt_FloatFn(CVar t, int64_t k, double v FL_HINT_PARAMS) {
    if (LIKELY(t.type_ == VAR_TABLE && (!(t.flag_ & CONST_FLAG) || FL_IN_CONST_INIT))) {
        VarTable *tbl = t.data_.t;
        uint64_t idx = (uint64_t) k - 1;
        if (LIKELY(idx < (uint64_t) tbl->arr_size_ && tbl->arr_[idx].type_ != VAR_NIL)) {
            tbl->arr_[idx].type_ = VAR_FLOAT;
            tbl->arr_[idx].flag_ = 0;
            tbl->arr_[idx].data_.f = v;
            return;
        }
    }
    CVar cv;
    cv.type_ = VAR_FLOAT;
    cv.flag_ = 0;
    cv.data_.f = v;
    FlSetTableIntImpl(t, k, cv FL_HINT_PASS);
    if (LIKELY(t.type_ == VAR_TABLE)) {
        FlSeqNoteIntSet(t.data_.t, k, false);
    }
}

#define FlSetTableInt_Float(...) FlSetTableInt_FloatFn(__VA_ARGS__ FL_HINT_ARGS)

static inline void FlSetTableInt_BoolFn(CVar t, int64_t k, bool b FL_HINT_PARAMS) {
    if (LIKELY(t.type_ == VAR_TABLE && (!(t.flag_ & CONST_FLAG) || FL_IN_CONST_INIT))) {
        VarTable *tbl = t.data_.t;
        uint64_t idx = (uint64_t) k - 1;
        if (LIKELY(idx < (uint64_t) tbl->arr_size_ && tbl->arr_[idx].type_ != VAR_NIL)) {
            tbl->arr_[idx].type_ = VAR_BOOL;
            tbl->arr_[idx].flag_ = 0;
            tbl->arr_[idx].data_.b = b;
            return;
        }
    }
    CVar cv;
    cv.type_ = VAR_BOOL;
    cv.flag_ = 0;
    cv.data_.b = b;
    FlSetTableIntImpl(t, k, cv FL_HINT_PASS);
    if (LIKELY(t.type_ == VAR_TABLE)) {
        FlSeqNoteIntSet(t.data_.t, k, false);
    }
}

#define FlSetTableInt_Bool(...) FlSetTableInt_BoolFn(__VA_ARGS__ FL_HINT_ARGS)

static inline CVar FlGetTableStrIdFn(CVar t, int64_t str_id FL_HINT_PARAMS) {
    if (UNLIKELY(t.type_ != VAR_TABLE)) {
        FL_RAISE_HINT(_S, "attempt to index a non-table value");
    }
    VarTable *tbl = t.data_.t;
    if (UNLIKELY(tbl->spec_get)) {
        CVar k;
        k.type_ = VAR_STRINGID;
        k.flag_ = 0;
        k.data_.i = str_id;
        bool __finish = false;
        CVar __r = tbl->spec_get(tbl, k, &__finish);
        if (__finish) return __r;
    }
    // hash fallback
    if (UNLIKELY(tbl->count_ == 0)) {
        return (CVar) {VAR_NIL};
    }
    VarString *vs = (VarString *) str_id;
    uint32_t h = LIKELY(vs->hash_ != 0) ? vs->hash_ : (vs->hash_ = FlHashString(vs->data_, vs->size_));
    if (LIKELY(tbl->bucket_count_ == 0)) {
        for (uint32_t i = 0; i < tbl->count_; ++i) {
            if (tbl->quick_data_[i].hash == h) {
                CVar ek = tbl->quick_data_[i].key;
                if (LIKELY(ek.type_ == VAR_STRINGID)) {
                    if (ek.data_.i == str_id) {
                        return tbl->quick_data_[i].val;
                    }
                    VarString *evs = (VarString *) ek.data_.i;
                    if (evs->size_ == vs->size_ && memcmp(evs->data_, vs->data_, vs->size_) == 0) {
                        return tbl->quick_data_[i].val;
                    }
                } else if (UNLIKELY(ek.type_ == VAR_STRING)) {
                    if (ek.data_.s->size_ == vs->size_ && memcmp(ek.data_.s->data_, vs->data_, vs->size_) == 0) {
                        return tbl->quick_data_[i].val;
                    }
                }
            }
        }
    } else {
        uint32_t mask = tbl->bucket_count_ - 1;
        uint32_t idx = h & mask;
        TableNode *curr = &tbl->nodes_[idx];
        if (UNLIKELY(curr->entry.key.type_ == VAR_NIL)) {
            return (CVar) {VAR_NIL};
        }
        while (1) {
            if (curr->entry.hash == h) {
                CVar ek = curr->entry.key;
                if (LIKELY(ek.type_ == VAR_STRINGID)) {
                    if (ek.data_.i == str_id) {
                        return curr->entry.val;
                    }
                    VarString *evs = (VarString *) ek.data_.i;
                    if (evs->size_ == vs->size_ && memcmp(evs->data_, vs->data_, vs->size_) == 0) {
                        return curr->entry.val;
                    }
                } else if (UNLIKELY(ek.type_ == VAR_STRING)) {
                    if (ek.data_.s->size_ == vs->size_ && memcmp(ek.data_.s->data_, vs->data_, vs->size_) == 0) {
                        return curr->entry.val;
                    }
                }
            }
            uint32_t next = curr->next;
            if (next == 0xFFFFFFFF) {
                break;
            }
            curr = &tbl->nodes_[next];
        }
    }
    return (CVar) {VAR_NIL};
}

#define FlGetTableStrId(...) FlGetTableStrIdFn(__VA_ARGS__ FL_HINT_ARGS)

static inline void FlSetTableStrIdFn(CVar t, int64_t str_id, CVar v FL_HINT_PARAMS) {
    if (UNLIKELY(t.type_ != VAR_TABLE)) {
        FL_RAISE_HINT(_S, "attempt to index a non-table value");
    }
    FL_CHECK_CONST_TABLE_HINT(t);
    VarTable *tbl = t.data_.t;
    if (UNLIKELY(tbl->spec_set)) {
        CVar k;
        k.type_ = VAR_STRINGID;
        k.flag_ = 0;
        k.data_.i = str_id;
        bool __finish = false;
        tbl->spec_set(tbl, k, v, &__finish);
        if (__finish) return;
    }
    // hash fallback
    VarString *vs = (VarString *) str_id;
    uint32_t h = LIKELY(vs->hash_ != 0) ? vs->hash_ : (vs->hash_ = FlHashString(vs->data_, vs->size_));
    CVar key_cvar;
    key_cvar.type_ = VAR_STRINGID;
    key_cvar.flag_ = 0;
    key_cvar.data_.i = str_id;
    if (UNLIKELY(v.type_ == VAR_NIL)) {
        FlSetTableFn((CVar) {.type_ = VAR_TABLE, .data_.t = tbl}, key_cvar, v FL_HINT_PASS);
        return;
    }
    if (LIKELY(tbl->bucket_count_ == 0)) {
        for (uint32_t i = 0; i < tbl->count_; ++i) {
            if (tbl->quick_data_[i].hash == h) {
                CVar ek = tbl->quick_data_[i].key;
                if (LIKELY(ek.type_ == VAR_STRINGID)) {
                    if (ek.data_.i == str_id) {
                        tbl->quick_data_[i].val = v;
                        return;
                    }
                    VarString *evs = (VarString *) ek.data_.i;
                    if (evs->size_ == vs->size_ && memcmp(evs->data_, vs->data_, vs->size_) == 0) {
                        tbl->quick_data_[i].val = v;
                        return;
                    }
                } else if (UNLIKELY(ek.type_ == VAR_STRING)) {
                    if (ek.data_.s->size_ == vs->size_ && memcmp(ek.data_.s->data_, vs->data_, vs->size_) == 0) {
                        tbl->quick_data_[i].val = v;
                        return;
                    }
                }
            }
        }
        if (tbl->count_ < 8) {
            tbl->quick_data_[tbl->count_].key = key_cvar;
            tbl->quick_data_[tbl->count_].val = v;
            tbl->quick_data_[tbl->count_].hash = h;
            tbl->count_++;
            return;
        }
        FlTableRehash(tbl);
    }
    if (UNLIKELY(tbl->count_ >= tbl->bucket_count_ || tbl->free_list_idx_ == 0xFFFFFFFF)) {
        FlTableRehash(tbl);
    }
    FlTableInsertRaw(tbl, key_cvar, v, h);
}

#define FlSetTableStrId(...) FlSetTableStrIdFn(__VA_ARGS__ FL_HINT_ARGS)

static inline void FlTableExpandMultiFn(CVar t, int64_t start_idx, CVar v FL_HINT_PARAMS) {
    if (LIKELY(v.type_ != VAR_MULTI)) {
        FlSetTableIntFn(t, start_idx, v FL_HINT_PASS);
    } else {
        VarMulti *m = v.data_.m;
        for (uint32_t i = 0; i < m->count; ++i) {
            FlSetTableIntFn(t, start_idx + i, m->vars[i] FL_HINT_PASS);
        }
    }
}

#define FlTableExpandMulti(...) FlTableExpandMultiFn(__VA_ARGS__ FL_HINT_ARGS)

#define CheckNum(v)                                                                                                                                                                                    \
    do {                                                                                                                                                                                               \
        if (UNLIKELY((v).type_ != VAR_INT && (v).type_ != VAR_FLOAT)) {                                                                                                                                \
            FL_RAISE(_S, "attempt to perform arithmetic on non-numeric value");                                                                                                                        \
        }                                                                                                                                                                                              \
    } while (0)
#define CheckNumHint(v)                                                                                                                                                                                \
    do {                                                                                                                                                                                               \
        if (UNLIKELY((v).type_ != VAR_INT && (v).type_ != VAR_FLOAT)) {                                                                                                                                \
            FL_RAISE_HINT(_S, "attempt to perform arithmetic on non-numeric value");                                                                                                                   \
        }                                                                                                                                                                                              \
    } while (0)

#define CheckInt(v, result)                                                                                                                                                                            \
    do {                                                                                                                                                                                               \
        if (LIKELY((v).type_ == VAR_INT)) {                                                                                                                                                            \
            (result) = (v).data_.i;                                                                                                                                                                    \
        } else if (UNLIKELY((v).type_ == VAR_FLOAT)) {                                                                                                                                                 \
            if (!FlDoubleFitsInt64((v).data_.f, &(result))) {                                                                                                                                          \
                FL_RAISE(_S, "number has no integer representation");                                                                                                                                  \
            }                                                                                                                                                                                          \
        } else {                                                                                                                                                                                       \
            FL_RAISE(_S, "attempt to perform bitwise operation on non-numeric value");                                                                                                                 \
            (result) = 0;                                                                                                                                                                              \
        }                                                                                                                                                                                              \
    } while (0)

#define CVAR_TO_DOUBLE(v) ((v).type_ == VAR_INT ? (double) (v).data_.i : (v).data_.f)

#define FL_INT_ADD(a, b) ((int64_t) ((uint64_t) (int64_t) (a) + (uint64_t) (int64_t) (b)))
#define FL_INT_SUB(a, b) ((int64_t) ((uint64_t) (int64_t) (a) - (uint64_t) (int64_t) (b)))
#define FL_INT_MUL(a, b) ((int64_t) ((uint64_t) (int64_t) (a) * (uint64_t) (int64_t) (b)))

#define OP_ARITH_IMPL(a, b, res, op)                                                                                                                                                                   \
    do {                                                                                                                                                                                ]=]
local embedded_chunk_9 = [=[               \
        CVar _ra = (a);                                                                                                                                                                                \
        CVar _rb = (b);                                                                                                                                                                                \
        if (LIKELY(_ra.type_ == VAR_INT && _rb.type_ == VAR_INT)) {                                                                                                                                    \
            SET_INT(res, _ra.data_.i op _rb.data_.i);                                                                                                                                                  \
        } else {                                                                                                                                                                                       \
            CheckNum(_ra);                                                                                                                                                                             \
            CheckNum(_rb);                                                                                                                                                                             \
            SET_FLOAT(res, CVAR_TO_DOUBLE(_ra) op CVAR_TO_DOUBLE(_rb));                                                                                                                                \
        }                                                                                                                                                                                              \
    } while (0)

#define OpAdd(a, b, res)                                                                                                                                                                               \
    do {                                                                                                                                                                                               \
        CVar _ra = (a);                                                                                                                                                                                \
        CVar _rb = (b);                                                                                                                                                                                \
        if (LIKELY(_ra.type_ == VAR_INT && _rb.type_ == VAR_INT)) {                                                                                                                                    \
            SET_INT(res, FL_INT_ADD(_ra.data_.i, _rb.data_.i));                                                                                                                                        \
        } else {                                                                                                                                                                                       \
            CheckNum(_ra);                                                                                                                                                                             \
            CheckNum(_rb);                                                                                                                                                                             \
            SET_FLOAT(res, CVAR_TO_DOUBLE(_ra) + CVAR_TO_DOUBLE(_rb));                                                                                                                                 \
        }                                                                                                                                                                                              \
    } while (0)
#define OpSub(a, b, res)                                                                                                                                                                               \
    do {                                                                                                                                                                                               \
        CVar _ra = (a);                                                                                                                                                                                \
        CVar _rb = (b);                                                                                                                                                                                \
        if (LIKELY(_ra.type_ == VAR_INT && _rb.type_ == VAR_INT)) {                                                                                                                                    \
            SET_INT(res, FL_INT_SUB(_ra.data_.i, _rb.data_.i));                                                                                                                                        \
        } else {                                                                                                                                                                                       \
            CheckNum(_ra);                                                                                                                                                                             \
            CheckNum(_rb);                                                                                                                                                                             \
            SET_FLOAT(res, CVAR_TO_DOUBLE(_ra) - CVAR_TO_DOUBLE(_rb));                                                                                                                                 \
        }                                                                                                                                                                                              \
    } while (0)
#define OpMul(a, b, res)                                                                                                                                                                               \
    do {                                                                                                                                                                                               \
        CVar _ra = (a);                                                                                                                                                                                \
        CVar _rb = (b);                                                                                                                                                                                \
        if (LIKELY(_ra.type_ == VAR_INT && _rb.type_ == VAR_INT)) {                                                                                                                                    \
            SET_INT(res, FL_INT_MUL(_ra.data_.i, _rb.data_.i));                                                                                                                                        \
        } else {                                                                                                                                                                                       \
            CheckNum(_ra);                                                                                                                                                                             \
            CheckNum(_rb);                                                                                                                                                                             \
            SET_FLOAT(res, CVAR_TO_DOUBLE(_ra) * CVAR_TO_DOUBLE(_rb));                                                                                                                                 \
        }                                                                                                                                                                                              \
    } while (0)

#define OpDiv(a, b, res)                                                                                                                                                                               \
    do {                                                                                                                                                                                               \
        CVar _ra = (a);                                                                                                                                                                                \
        CVar _rb = (b);                                                                                                                                                                                \
        CheckNum(_ra);                                                                                                                                                                                 \
        CheckNum(_rb);                                                                                                                                                                                 \
        SET_FLOAT(res, CVAR_TO_DOUBLE(_ra) / CVAR_TO_DOUBLE(_rb));                                                                                                                                     \
    } while (0)

#define OpFloorDiv(a, b, res)                                                                                                                                                                          \
    do {                                                                                                                                                                                               \
        CVar _ra = (a);                                                                                                                                                                                \
        CVar _rb = (b);                                                                                                                                                                                \
        if (LIKELY(_ra.type_ == VAR_INT && _rb.type_ == VAR_INT)) {                                                                                                                                    \
            int64_t _q;                                                                                                                                                                                \
            FlFloorDivInt(_ra.data_.i, _rb.data_.i, _q);                                                                                                                                               \
            SET_INT(res, _q);                                                                                                                                                                          \
        } else {                                                                                                                                                                                       \
            CheckNum(_ra);                                                                                                                                                                             \
            CheckNum(_rb);                                                                                                                                                                             \
            SET_FLOAT(res, floor(CVAR_TO_DOUBLE(_ra) / CVAR_TO_DOUBLE(_rb)));                                                                                                                          \
        }                                                                                                                                                                                              \
    } while (0)

#define OpPow(a, b, res)                                                                                                                                                                               \
    do {                                                                                                                                                                                               \
        CVar _ra = (a);                                                                                                                                                                                \
        CVar _rb = (b);                                                                                                                                                                                \
        CheckNum(_ra);                                                                                                                                                                                 \
        CheckNum(_rb);                                                                                                                                                                                 \
        SET_FLOAT(res, pow(CVAR_TO_DOUBLE(_ra), CVAR_TO_DOUBLE(_rb)));                                                                                                                                 \
    } while (0)

#define OpMod(a, b, res)                                                                                                                                                                               \
    do {                                                                                                                                                                                               \
        CVar _ra = (a);                                                                                                                                                                                \
        CVar _rb = (b);                                                                                                                                                                                \
        if (LIKELY(_ra.type_ == VAR_INT && _rb.type_ == VAR_INT)) {                                                                                                                                    \
            int64_t _r;                                                                                                                                                                                \
            FlModInt(_ra.data_.i, _rb.data_.i, _r);                                                                                                                                                    \
            SET_INT(res, _r);                                                                                                                                                                          \
        } else {                                                                                                                                                                                       \
            CheckNum(_ra);                                                                                                                                                                             \
            CheckNum(_rb);                                                                                                                                                                             \
            double _fa = CVAR_TO_DOUBLE(_ra);                                                                                                                             ]=]
local embedded_chunk_10 = [=[                             \
            double _fb = CVAR_TO_DOUBLE(_rb);                                                                                                                                                          \
            SET_FLOAT(res, _fa - _fb * floor(_fa / _fb));                                                                                                                                              \
        }                                                                                                                                                                                              \
    } while (0)

#define OP_BIT_IMPL(a, b, res, op)                                                                                                                                                                     \
    do {                                                                                                                                                                                               \
        int64_t _ai;                                                                                                                                                                                   \
        int64_t _bi;                                                                                                                                                                                   \
        CheckInt(a, _ai);                                                                                                                                                                              \
        CheckInt(b, _bi);                                                                                                                                                                              \
        SET_INT(res, _ai op _bi);                                                                                                                                                                      \
    } while (0)

#define OpBitAnd(a, b, res) OP_BIT_IMPL(a, b, res, &)
#define OpBitXor(a, b, res) OP_BIT_IMPL(a, b, res, ^)
#define OpBitOr(a, b, res) OP_BIT_IMPL(a, b, res, |)

#define OP_SHIFT_IMPL(a, b, res, _right)                                                                                                                                                               \
    do {                                                                                                                                                                                               \
        int64_t _ai;                                                                                                                                                                                   \
        int64_t _bi;                                                                                                                                                                                   \
        CheckInt(a, _ai);                                                                                                                                                                              \
        CheckInt(b, _bi);                                                                                                                                                                              \
        if (_bi >= 64 || _bi <= -64) {                                                                                                                                                                 \
            SET_INT(res, 0);                                                                                                                                                                           \
        } else if (_bi >= 0) {                                                                                                                                                                         \
            SET_INT(res, (int64_t) ((_right) ? ((uint64_t) _ai >> _bi) : ((uint64_t) _ai << _bi)));                                                                                                    \
        } else {                                                                                                                                                                                       \
            SET_INT(res, (int64_t) ((_right) ? ((uint64_t) _ai << (-_bi)) : ((uint64_t) _ai >> (-_bi))));                                                                                              \
        }                                                                                                                                                                                              \
    } while (0)

#define OpRightShift(a, b, res) OP_SHIFT_IMPL(a, b, res, 1)
#define OpLeftShift(a, b, res) OP_SHIFT_IMPL(a, b, res, 0)

static inline bool FlCmpLtFn(CVar a, CVar b FL_HINT_PARAMS) {
    if (LIKELY(a.type_ == VAR_INT && b.type_ == VAR_INT)) {
        return a.data_.i < b.data_.i;
    }
    CheckNumHint(a);
    CheckNumHint(b);
    if (a.type_ == VAR_INT) {
        return !isnan(b.data_.f) && FlCompareIntDouble(a.data_.i, b.data_.f) < 0;
    } else if (b.type_ == VAR_INT) {
        return !isnan(a.data_.f) && 0 < FlCompareIntDouble(b.data_.i, a.data_.f);
    } else {
        return a.data_.f < b.data_.f;
    }
}

#define FlCmpLt(...) FlCmpLtFn(__VA_ARGS__ FL_HINT_ARGS)

static inline bool FlCmpGtFn(CVar a, CVar b FL_HINT_PARAMS) {
    if (LIKELY(a.type_ == VAR_INT && b.type_ == VAR_INT)) {
        return a.data_.i > b.data_.i;
    }
    CheckNumHint(a);
    CheckNumHint(b);
    if (a.type_ == VAR_INT) {
        return !isnan(b.data_.f) && FlCompareIntDouble(a.data_.i, b.data_.f) > 0;
    } else if (b.type_ == VAR_INT) {
        return !isnan(a.data_.f) && 0 > FlCompareIntDouble(b.data_.i, a.data_.f);
    } else {
        return a.data_.f > b.data_.f;
    }
}

#define FlCmpGt(...) FlCmpGtFn(__VA_ARGS__ FL_HINT_ARGS)

static inline bool FlCmpLeFn(CVar a, CVar b FL_HINT_PARAMS) {
    if (LIKELY(a.type_ == VAR_INT && b.type_ == VAR_INT)) {
        return a.data_.i <= b.data_.i;
    }
    CheckNumHint(a);
    CheckNumHint(b);
    if (a.type_ == VAR_INT) {
        return !isnan(b.data_.f) && FlCompareIntDouble(a.data_.i, b.data_.f) <= 0;
    } else if (b.type_ == VAR_INT) {
        return !isnan(a.data_.f) && 0 <= FlCompareIntDouble(b.data_.i, a.data_.f);
    } else {
        return a.data_.f <= b.data_.f;
    }
}

#define FlCmpLe(...) FlCmpLeFn(__VA_ARGS__ FL_HINT_ARGS)

static inline bool FlCmpGeFn(CVar a, CVar b FL_HINT_PARAMS) {
    if (LIKELY(a.type_ == VAR_INT && b.type_ == VAR_INT)) {
        return a.data_.i >= b.data_.i;
    }
    CheckNumHint(a);
    CheckNumHint(b);
    if (a.type_ == VAR_INT) {
        return !isnan(b.data_.f) && FlCompareIntDouble(a.data_.i, b.data_.f) >= 0;
    } else if (b.type_ == VAR_INT) {
        return !isnan(a.data_.f) && 0 >= FlCompareIntDouble(b.data_.i, a.data_.f);
    } else {
        return a.data_.f >= b.data_.f;
    }
}

#define FlCmpGe(...) FlCmpGeFn(__VA_ARGS__ FL_HINT_ARGS)

static inline bool FlCmpEq(CVar a, CVar b) {
    bool _eq;
    VarEqual(a, b, _eq);
    return _eq;
}

static inline bool FlCmpNe(CVar a, CVar b) {
    bool _eq;
    VarEqual(a, b, _eq);
    return !_eq;
}

#define OpLt(a, b, res) SET_BOOL(res, FlCmpLt(a, b))
#define OpGt(a, b, res) SET_BOOL(res, FlCmpGt(a, b))
#define OpLe(a, b, res) SET_BOOL(res, FlCmpLe(a, b))
#define OpGe(a, b, res) SET_BOOL(res, FlCmpGe(a, b))

#define OpEq(a, b, res) SET_BOOL(res, FlCmpEq(a, b))

#define OpNe(a, b, res) SET_BOOL(res, FlCmpNe(a, b))

#define OpNot(a, res)                                                                                                                                                                                  \
    do {                                                                                                                                                                                               \
        bool _bt;                                                                                                                                                                                      \
        IsTrue(a, _bt);                                                                                                                                                                                \
        SET_BOOL(res, !_bt);                                                                                                                                                                           \
    } while (0)

#define OpUnaryMinus(a, res)                                                                                                                                                                           \
    do {                                                                                                                                                                                               \
        CVar _ra = (a);                                                                                                                                                                                \
        if (LIKELY(_ra.type_ == VAR_INT)) {                                                                                                                                                            \
            SET_INT(res, FL_INT_SUB(0, _ra.data_.i));                                                                                                                                                  \
        } else {                                                                                                                                                                                       \
            CheckNum(_ra);                                                                                                                                                                             \
            SET_FLOAT(res, -_ra.data_.f);                                                                                                                                                              \
        }                                                                                                                                                                                              \
    } while (0)

#define OpBitNot(a, res)                                                                                                                                                                               \
    do {                                                                                                                                                                                               \
        int64_t _ai;                                                                                                                                                                                   \
        CheckInt(a, _ai);                                                                                                                                                                              \
        SET_INT(res, ~_ai);                                                                                                                                                                            \
    } while (0)

#define OpLen(a, res)                                                                                                                                                                                  \
    do {                                                                                                                                                                                               \
        CVar _lv = (a);                                                                                                                                                                                \
        if (LIKELY(_lv.type_ == VAR_STRING)) {                                                                                                                                                         \
            SET_INT(res, STR_SIZE(_lv.data_.s));                                                                                                                                                       \
        } else if (_lv.type_ == VAR_STRINGID) {                                                                                                                                                        \
            SET_INT(res, STR_SIZE((VarString *) _lv.data_.i));                                                                                                                                         \
        } else if (_lv.type_ == VAR_TABLE) {                                                                                                                                                           \
            SET_INT(res, FlGetTableSeqLen(_lv.data_.t));                                                                                                                                               \
        } else {                                                                                                                                                                                       \
            FL_RAISE(_S, "attempt to get length of a non-string/table value");                                                                                                                         \
        }                                                                                                                                                                                              \
    } while (0)

#define OpConcat(a, b, res)                                                                                                                                                                            \
    do {                                                                                                                                                                                               \
        res = FlConcat(a, b);                                                                                                                                                                          \
    } while (0)

static inline int FlFastItoA(int64_t v, char *buf) {
    if (v == 0) {
        buf[0] = '0';
        return 1;
    }
    char tmp[24];
    int i = 0;
    bool neg = false;
    uint64_t u;
    if (v < 0) {
        neg = true;
        u = 0ULL - (uint64_t) v;
    } else {
        u = (uint64_t) v;
    }
    while (u > 0) {
        tmp[i++] = (char) ('0' + (u % 10));
        u /= 10;
    }
    int len = 0;
    if (neg) {
        buf[len++] = '-';
    }
    while (i > 0) {
        buf[len++] = tmp[--i];
    }
    return len;
}

static inline int FlVarToStr(CVar v, char *buf, int buf_size FL_HINT_PARAMS) {
    switch (v.type_) {
        case VAR_NIL:
            memcpy(buf, "nil", 3);
            buf[3] = '\0';
            return 3;
        case VAR_BOOL:
            if (v.data_.b) {
                memcpy(buf, "true", 4);
                buf[4] = '\0';
                return 4;
            } else {
                memcpy(buf, "false", 5);
                buf[5] = '\0';
                return 5;
            }
        case VAR_INT:
            return FlFastItoA(v.data_.i, buf);
        case VAR_FLOAT: {
            /* Lua 5.4 tostringbuff: %.14g，结果只含数字和符号时补 .0 */
            int flen = snprintf(buf, buf_size, "%.14g", v.data_.f);
            int fi = 0;
            if (flen > 0 && flen < buf_size) {
                if (buf[fi] == '-') fi++;
                for (; fi < flen; fi++) {
                    if (buf[fi] < '0' || buf[fi] > '9') break;
                }
                if (fi == flen && flen + 2 < buf_size) {
                    buf[flen] = '.';
                    buf[flen + 1] = '0';
                    flen += 2;
                }
            }
            ]=]
local embedded_chunk_11 = [=[return flen;
        }
        case VAR_STRING:
        case VAR_STRINGID:
            FL_RAISE_HINT(_S, "FlVarToStr: string type should be handled by caller");
            return 0;
        case VAR_TABLE: {
            int __n = snprintf(buf, buf_size - 1, "table(0x%llx", (unsigned long long) (uintptr_t) v.data_.t);
            if (__n > 0 && __n < buf_size - 1) {
                buf[__n] = ')';
                buf[__n + 1] = '\0';
                return __n + 1;
            }
            return __n;
        }
        case VAR_CLOSURE: {
            int __n = snprintf(buf, buf_size - 1, "function(0x%llx", (unsigned long long) (uintptr_t) v.data_.cl);
            if (__n > 0 && __n < buf_size - 1) {
                buf[__n] = ')';
                buf[__n + 1] = '\0';
                return __n + 1;
            }
            return __n;
        }
        default:
            return 0;
    }
}

// Lua 的 .. 只接受字符串和数字，nil / bool / table / function 一律报错。
// 检查放在非字符串分支里，字符串拼接的快路径不受影响。
#define CONCAT_CHECK_NUMERIC(v)                                                                                                                                                                        \
    if (UNLIKELY((v).type_ != VAR_INT && (v).type_ != VAR_FLOAT)) {                                                                                                                                    \
        FL_RAISE(_S, "attempt to concatenate a non-string value");                                                                                                                                     \
    }

static inline CVar FlConcatFn(CVar a, CVar b FL_HINT_PARAMS) {
    char buf_a[64], buf_b[64];
    const char *sa = buf_a;
    int la;
    const char *sb = buf_b;
    int lb;
    if (LIKELY(a.type_ == VAR_STRING)) {
        sa = STR_DATA(a.data_.s);
        la = STR_SIZE(a.data_.s);
    } else if (a.type_ == VAR_STRINGID) {
        VarString *vs = (VarString *) a.data_.i;
        sa = STR_DATA(vs);
        la = STR_SIZE(vs);
    } else if (a.type_ == VAR_INT) {
        la = FlFastItoA(a.data_.i, buf_a);
    } else if (a.type_ == VAR_FLOAT) {
        la = FlVarToStr(a, buf_a, sizeof(buf_a) FL_HINT_PASS);
    } else {
        FL_RAISE_HINT(_S, "attempt to concatenate a non-string value");
        return (CVar) {VAR_NIL};
    }

    if (LIKELY(b.type_ == VAR_STRING)) {
        sb = STR_DATA(b.data_.s);
        lb = STR_SIZE(b.data_.s);
    } else if (b.type_ == VAR_STRINGID) {
        VarString *vs = (VarString *) b.data_.i;
        sb = STR_DATA(vs);
        lb = STR_SIZE(vs);
    } else if (b.type_ == VAR_INT) {
        lb = FlFastItoA(b.data_.i, buf_b);
    } else if (b.type_ == VAR_FLOAT) {
        lb = FlVarToStr(b, buf_b, sizeof(buf_b) FL_HINT_PASS);
    } else {
        FL_RAISE_HINT(_S, "attempt to concatenate a non-string value");
        return (CVar) {VAR_NIL};
    }

    int total = la + lb;
    if (UNLIKELY(total < la || total < lb)) {
        FL_RAISE_HINT(_S, "string concatenation result too long");
    }
    VarString *vs = (VarString *) FlFastAlloc(_S, sizeof(VarString) + total, FL_IN_CONST_INIT);
    vs->size_ = total;
    vs->hash_ = 0;
    memcpy(vs->data_, sa, la);
    memcpy(vs->data_ + la, sb, lb);
    CVar result;
    result.type_ = VAR_STRING;
    result.flag_ = 0;
    result.data_.s = vs;
    return result;
}

#define FlConcat(...) FlConcatFn(__VA_ARGS__ FL_HINT_ARGS)

// string.char(c) 单字节快路径
static inline CVar FlStringChar1Fn(int64_t c FL_HINT_PARAMS) {
    if (UNLIKELY(c < 0 || c > 255)) {
        FL_RAISE_HINT(_S, "bad argument to string.char: value out of range");
    }
    VarString *vs = (VarString *) FlFastAlloc(_S, sizeof(VarString) + 1, FL_IN_CONST_INIT);
    vs->size_ = 1;
    vs->hash_ = 0;
    vs->data_[0] = (char) c;
    CVar r;
    r.type_ = VAR_STRING;
    r.flag_ = 0;
    r.data_.s = vs;
    return r;
}

#define FlStringChar1(...) FlStringChar1Fn(__VA_ARGS__ FL_HINT_ARGS)

// string.lower / upper：ASCII 单遍 + 一次 arena 分配
static inline CVar FlStringLower(CVar s) {
    const char *src = 0;
    int len = 0;
    if (LIKELY(s.type_ == VAR_STRING)) {
        src = STR_DATA(s.data_.s);
        len = STR_SIZE(s.data_.s);
    } else if (s.type_ == VAR_STRINGID) {
        VarString *vs = (VarString *) s.data_.i;
        src = STR_DATA(vs);
        len = STR_SIZE(vs);
    } else {
        return FakeluaCallByName(_S, FAKELUA_JIT_TYPE, "string.lower", 1, s);
    }
    VarString *out = (VarString *) FlFastAlloc(_S, sizeof(VarString) + len, FL_IN_CONST_INIT);
    out->size_ = len;
    out->hash_ = 0;
#if FAKELUA_JIT_TYPE == 0
    FlHostStringLower(out->data_, src, len);
#else
    for (int i = 0; i < len; ++i) {
        unsigned char c = (unsigned char) src[i];
        out->data_[i] = (c >= 'A' && c <= 'Z') ? (char) (c + 32) : (char) c;
    }
#endif
    CVar r;
    r.type_ = VAR_STRING;
    r.flag_ = 0;
    r.data_.s = out;
    return r;
}

static inline CVar FlStringUpper(CVar s) {
    const char *src = 0;
    int len = 0;
    if (LIKELY(s.type_ == VAR_STRING)) {
        src = STR_DATA(s.data_.s);
        len = STR_SIZE(s.data_.s);
    } else if (s.type_ == VAR_STRINGID) {
        VarString *vs = (VarString *) s.data_.i;
        src = STR_DATA(vs);
        len = STR_SIZE(vs);
    } else {
        return FakeluaCallByName(_S, FAKELUA_JIT_TYPE, "string.upper", 1, s);
    }
    VarString *out = (VarString *) FlFastAlloc(_S, sizeof(VarString) + len, FL_IN_CONST_INIT);
    out->size_ = len;
    out->hash_ = 0;
#if FAKELUA_JIT_TYPE == 0
    FlHostStringUpper(out->data_, src, len);
#else
    for (int i = 0; i < len; ++i) {
        unsigned char c = (unsigned char) src[i];
        out->data_[i] = (c >= 'a' && c <= 'z') ? (char) (c - 32) : (char) c;
    }
#endif
    CVar r;
    r.type_ = VAR_STRING;
    r.flag_ = 0;
    r.data_.s = out;
    return r;
}

// string.byte(s, i) 单位置；越界返回 nil
static inline CVar FlStringByte1(CVar s, int64_t i) {
    const char *src = 0;
    int len = 0;
    if (LIKELY(s.type_ == VAR_STRING)) {
        src = STR_DATA(s.data_.s);
        len = STR_SIZE(s.data_.s);
    } else if (s.type_ == VAR_STRINGID) {
        VarString *vs = (VarString *) s.data_.i;
        src = STR_DATA(vs);
        len = STR_SIZE(vs);
    } else {
        return FakeluaCallByName(_S, FAKELUA_JIT_TYPE, "string.byte", 2, s, (CVar) {.type_ = VAR_INT, .data_.i = i});
    }
    if (i < 0) i = len + i + 1;
    if (UNLIKELY(i < 1 || i > len)) return FlAllocMulti(_S, 0);
    return (CVar) {.type_ = VAR_INT, .data_.i = (unsigned char) src[i - 1]};
}

// string.rep(s, n)：s 重复 n 次（无分隔符，最常见形式）
static inline CVar FlStringRep(CVar s, int64_t n) {
    const char *src = 0;
    int len = 0;
    if (LIKELY(s.type_ == VAR_STRING)) {
        src = STR_DATA(s.data_.s);
        len = STR_SIZE(s.data_.s);
    } else if (s.type_ == VAR_STRINGID) {
        VarString *vs = (VarString *) s.data_.i;
        src = STR_DATA(vs);
        len = STR_SIZE(vs);
    } else {
        return FakeluaCallByName(_S, FAKELUA_JIT_TYPE, "string.rep", 2, s, (CVar) {.type_ = VAR_INT, .data_.i = n});
    }
    if (n <= 0 || len == 0) {
        VarString *vs = (VarString *) FlFastAlloc(_S, sizeof(VarString) + 1, FL_IN_CONST_INIT);
        vs->size_ = 0;
        vs->hash_ = 0;
        vs->data_[0] = '\0';
        CVar r;
        r.type_ = VAR_STRING;
        r.flag_ = 0;
        r.data_.s = vs;
        return r;
    }
    // 防溢出：总长度超过 1G 回退 native。(n, len) 均转为 uint64_t 避免截断
    if ((uint64_t) n > (1073741824ULL / (uint64_t) len)) {
        return FakeluaCallByName(_S, FAKELUA_JIT_TYPE, "string.rep", 2, s, (CVar) {.type_ = VAR_INT, .data_.i = n});
    }
    int64_t total = (int64_t) len * n;
    VarString *out = (VarString *) FlFastAlloc(_S, sizeof(VarString) + total, FL_IN_CONST_INIT);
    out->size_ = total;
    out->hash_ = 0;
    char *dst = out->data_;
    for (int64_t i = 0; i < n; ++i) {
        memcpy(dst, src, len);
        dst += len;
    }
    CVar r;
    r.type_ = VAR_STRING;
    r.flag_ = 0;
    r.data_.s = out;
    return r;
}

// string.reverse(s)：字符串反转
static inline CVar FlStringReverse(CVar s) {
    const char *src = 0;
    int len = 0;
    if (LIKELY(s.type_ == VAR_STRING)) {
        src = STR_DATA(s.data_.s);
        len = STR_SIZE(s.data_.s);
    } else if (s.type_ == VAR_STRINGID) {
        VarString *vs = (VarString *) s.data_.i;
        src = STR_DATA(vs);
        len = STR_SIZE(vs);
    } else {
        return FakeluaCallByName(_S, FAKELUA_JIT_TYPE, "string.reverse", 1, s);
    }
    VarString *out = (VarString *) FlFastAlloc(_S, sizeof(VarString) + len, FL_IN_CONST_INIT);
    out->size_ = len;
    out->hash_ = 0;
#if FAKELUA_JIT_TYPE == 0
    FlHostStringReverse(out->data_, src, len);
#else
    for (int i = 0; i < len; ++i) {
        out->data_[i] = src[len - 1 - i];
    }
#endif
    CVar r;
    r.type_ = VAR_STRING;
    r.flag_ = 0;
    r.data_.s = out;
    return r;
}

// string.find(s, pattern, 1, true) 纯文本子串搜索（plain=true，从位置 1 开始）
static inline CVar FlStringFindPlain(CVar s, CVar pat) {
    const char *src = 0;
    int slen = 0;
    if (LIKELY(s.type_ == VAR_STRING)) {
        src = STR_DATA(s.data_.s);
        slen = STR_SIZE(s.data_.s);
    } else if (s.type_ == VAR_STRINGID) {
        VarString *vs = (VarString *) s.data_.i;
        src = STR_DATA(vs);
        slen = STR_SIZE(vs);
    } else {
        return FakeluaCallByName(_S, FAKELUA_JIT_TYPE, "string.find", 4, s, pat, (CVar) {.type_ = VAR_INT, .data_.i = 1}, (CVar) {.type_ = VAR_BOOL, .data_.b = true});
    }
    const char *psrc = 0;
    int plen = 0;
    if (LIKELY(pat.type_ == VAR_STRING)) {
        psrc = STR_DATA(pat.data_.s);
        plen = STR_SIZE(pat.data_.s);
    } else if (pat.type_ == VAR_STRINGID) {
        VarString *vs = (VarString *) pat.data_.i;
        psrc = STR_DATA(vs);
        plen = STR_SIZE(vs);
    } else {
        return FakeluaCallByName(_S, FAKELUA_JIT_TYPE, "string.find", 4, s, pat, (CVar) {.type_ = VAR_INT, .data_.i = 1}, (CVar) {.type_ = VAR_BOOL, .data_.b = true});
    }
    if (plen == 0) return (CVar) {.type_ = VAR_INT, .data_.i = 1};
    if (plen > slen) return (CVar) {VAR_NIL};
    /* memchr + memcmp，与 lua_pattern::Search 的字面量前缀扫描一致。 */
    const char *const last = src + (slen - plen);
    const char *cur = src;
    while (cur <= last) {
        const void *hit = memchr(cur, psrc[0], (size_t) (last + 1 - cur));
        if (hit == 0) return (CVar) {VAR_NIL};
        const char *cand = (const char *) hit;
        if (plen == 1 || memcmp(cand, psrc, (size_t) plen) == 0) {
            return (CVar) {.type_ = VAR_INT, .data_.i = (int64_t) (cand - src) + 1};
        }
        cur = cand + 1;
    }
    return (CVar) {VAR_NIL};
}

// string.format("%d", int)
static inline CVar FlFormatInt(int64_t v) {
    char buf[32];
    int n = FlFastItoA(v, buf);
    VarString *vs = (VarString *) FlFastAlloc(_S, sizeof(VarString) + n, FL_IN_CONST_INIT);
    vs->size_ = n;
    vs->hash_ = 0;
    memcpy(vs->data_, buf, (size_t) n);
    CVar r;
    r.type_ = VAR_STRING;
    r.flag_ = 0;
    r.data_.s = vs;
    return r;
}

// select("#", multi) / select(i, multi) 的内联辅助。
// 空 Multi（含空指针）是 0 个值。编译器把没有实参的 ... 传成 nil，所以 nil 也是 0。
// 其它单个值是 1 个值。
static inline CVar FlSelectHash(CVar vararg) {
    if (vararg.type_ == VAR_MULTI) {
        if (vararg.data_.m == NULL) return (CVar) {.type_ = VAR_INT, .data_.i = 0};
        return (CVar) {.type_ = VAR_INT, .data_.i = (int64_t) vararg.data_.m->count};
    }
    if (vararg.type_ == VAR_NIL) return (CVar) {.type_ = VAR_INT, .data_.i = 0};
    return (CVar) {.type_ = VAR_INT, .data_.i = 1};
}

static inline CVar FlSelectIndexFn(int64_t idx, CVar vararg FL_HINT_PARAMS) {
    if (vararg.type_ == VAR_MULTI) {
        VarMulti *m = vararg.data_.m;
        int64_t count = (m != NULL) ? (int64_t) m->count : 0;
        if (idx < 0) {
            if (idx < -count - 1) FL_RAISE_HINT(_S, "bad argument #1 to 'select': index out of range");
            idx = count + idx + 1;
        }
        if (idx < 1) FL_RAISE_HINT(_S, "bad argument #1 to 'select': index out of range");
        if (idx > count || m == NULL) return FlAllocMulti(_S, 0);
        uint32_t start = (uint32_t) (idx - 1);
        uint32_t nret = m->count - start;
        if (nret == 1) return m->vars[start];
        return FlSliceMulti(_S, vararg, start);
    }
    // 没有实参的 ... 传进来是 nil，和空 Multi 一样是 0 个值。
    // 正下标返回空，0 和负数都越界。Multi 在上面已经返回，这里碰不到热路径。
    if (vararg.type_ == VAR_NIL) {
        if (idx < 1) FL_RAISE_HINT(_S, "bad argument #1 to 'select': index out of range");
        return FlAllocMulti(_S, 0);
    }
    /* 其它单个实参是 1 个值。越界下标报错；超过末尾返回 0 个值。 */
    if (idx < 0) {
        if (idx < -2) FL_RAISE_HINT(_S, "bad argument #1 to 'select': index out of range");
        idx = idx + 2;
    }
    if (idx < 1) FL_RAISE_HINT(_S, "bad argument #1 to 'select': index out of range");
    if (idx > 1) return FlAllocMulti(_S, 0);
    return vararg;
}

#define FlSelectIndex(...) FlSelectIndexFn(__VA_ARGS__ FL_HINT_ARGS)

// tonumber 热路径：数字直通；纯十进制整数字符串本地解析；其余回退 native
static inline int FlIsSpaceByte(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

static inline CVar FlTonumber(CVar v) {
    if (LIKELY(v.type_ == VAR_INT || v.type_ == VAR_FLOAT)) return v;
    const char *p = 0;
    int len = 0;
    if (LIKELY(v.type_ == VAR_STRING)) {
        p = STR_DATA(v.data_.s);
        len = STR_SIZE(v.data_.s);
    } else if (v.type_ == VAR_STRINGID) {
        VarString *vs = (VarString *) v.data_.i;
        p = STR_DATA(vs);
        len = STR_SIZE(vs);
    } else {
        return (CVar) {VAR_NIL};
    }
    while (len > 0 && FlIsSpaceByte((unsigned char) p[0])) {
        ++p;
        --len;
    }
    while (len > 0 && FlIsSpaceByte((unsigned char) p[len - 1])) {
        --len;
    }
    if (len <= 0) return (CVar) {VAR_NIL};
    // 0x 十六进制等复杂形式走 native
    if (len >= 2 && p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
        return FakeluaCallByName(_S, FAKELUA_JIT_TYPE, "tonumber", 1, v);
    }
    if (len >= 3 && (p[0] == '+' || p[0] == '-') && p[1] == '0' && (p[2] == 'x' || p[2] == 'X')) {
        return FakeluaCallByName(_S, FAKELUA_JIT_TYPE, "tonumber", 1, v);
    }
    int neg = 0;
    int i = 0;
    if (p[0] == '+') {
        i = 1;
    } else if (p[0] == '-') {
        neg = 1;
        i = 1;
    }
    if (i >= len) return (CVar) {VAR_NIL};
    // 含小数点/指数 → native
    {
        int j;
        for (j = i; j < len; ++j) {
            unsigned char c = (unsigned char) p[j];
            if (c == '.' || c == 'e' || c == 'E') {
                return FakeluaCallByName(_S, FAKELUA_JIT_TYPE, "tonumber", 1, v);
            }
            if (c < '0' || c > '9') return (CVar) {VAR_NIL};
        }
    }
    int64_t val = 0;
    for (; i < len; ++i) {
        // 溢出检查：val * 10 + digit > INT64_MAX 时回退到 native（返回 float）
        // 阈值: (INT64_MAX - digit) / 10，等价于 val > (INT64_MAX - digit) / 10
        int digit = p[i] - '0';
        if (val > (INT64_MAX - digit) / 10) {
            return FakeluaCallByName(_S, FAKELUA_JIT_TYPE, "tonumber", 1, v);
        }
        val = val * 10 + digit;
    }
    if (neg) val = -val;
    return (CVar) {.type_ = VAR_INT, .data_.i = val};
}

// 空表预扩到至少 need 个桶（反复 FlTableRehash，空表拷贝成本可忽略）
static inline void FlEnsureTableBuckets(VarTable *tbl, uint32_t need) {
    if (need < 1) need = 1;
    uint32_t target = need - 1;
    target |= target >> 1;
    target |= target >> 2;
    target |= target >> 4;
    target |= target >> 8;
    target |= target >> 16;
    target += 1;
    while (tbl->bucket_count_ < target) {
        FlTableRehash(tbl);
        if (UNLIKELY(tbl->bucket_count_ == 0)) break;
    }
}

// 空表预扩容的]=]
local embedded_chunk_12 = [=[节点数组必须能一次分配出来（与 native_table.cpp 的 MovePresizeFits 一致）。
static inline int FlMovePresizeFits(uint64_t count) {
    if (count == 0 || count > 0xFFFFFFFFULL) return 0;
    uint32_t min_buckets = (uint32_t) count;
    uint32_t buckets = min_buckets - 1;
    buckets |= buckets >> 1;
    buckets |= buckets >> 2;
    buckets |= buckets >> 4;
    buckets |= buckets >> 8;
    buckets |= buckets >> 16;
    buckets += 1;
    if (buckets < min_buckets) return 0;
    uint64_t total = (uint64_t) buckets + (uint64_t) (buckets / 2);
    uint64_t bytes = total * sizeof(TableNode) + total * sizeof(uint32_t);
    return bytes <= (1024ULL * 1024ULL);
}

// table.move 内联实现（完整对齐 Lua 5.4 边界/回绕检查与同表重叠后向拷贝）
static inline CVar FlTableMoveFn(CVar src, int64_t f, int64_t e, int64_t t, CVar dst FL_HINT_PARAMS) {
    if (dst.type_ == VAR_NIL) dst = src;
    if (UNLIKELY(src.type_ != VAR_TABLE || !src.data_.t || dst.type_ != VAR_TABLE || !dst.data_.t)) {
        FL_RAISE_HINT(_S, "bad argument to 'table.move' (table expected)");
    }
    FL_CHECK_CONST_TABLE_HINT(dst);
    if (e >= f) {
        uint64_t count = (uint64_t) e - (uint64_t) f + 1;
        if (UNLIKELY(count == 0 || count > (uint64_t) INT64_MAX)) {
            FL_RAISE_HINT(_S, "bad argument #3 to 'table.move' (too many elements to move)");
        }
        uint64_t last_off = count - 1;
        if (UNLIKELY(t > 0 && (uint64_t) t > (uint64_t) INT64_MAX - last_off)) {
            FL_RAISE_HINT(_S, "bad argument #4 to 'table.move' (destination wrap around)");
        }
        int64_t icount = (int64_t) count;
        int same = (src.data_.t == dst.data_.t);
        if (!same && dst.data_.t->count_ == 0 && icount > 8 && t != (int64_t) dst.data_.t->arr_size_ + 1 && FlMovePresizeFits(count)) {
            FlEnsureTableBuckets(dst.data_.t, (uint32_t) icount);
        }
        if (!same || t <= f || t > e) {
            int64_t i;
            for (i = 0; i < icount; ++i) {
                CVar val = FlGetTableIntFn(src, (int64_t) ((uint64_t) f + (uint64_t) i) FL_HINT_PASS);
                FlSetTableIntFn(dst, (int64_t) ((uint64_t) t + (uint64_t) i), val FL_HINT_PASS);
            }
        } else {
            int64_t i;
            for (i = icount - 1; i >= 0; --i) {
                CVar val = FlGetTableIntFn(src, (int64_t) ((uint64_t) f + (uint64_t) i) FL_HINT_PASS);
                FlSetTableIntFn(dst, (int64_t) ((uint64_t) t + (uint64_t) i), val FL_HINT_PASS);
            }
        }
    }
    return dst;
}

#define FlTableMove(...) FlTableMoveFn(__VA_ARGS__ FL_HINT_ARGS)

// table.unpack 内联实现（完整对齐 Lua 5.4 区间回绕与单块分配上限检查）
static inline CVar FlTableUnpackFn(CVar tbl, int64_t start_i, int64_t end_j FL_HINT_PARAMS) {
    if (start_i > end_j) return FlAllocMulti(_S, 0);
    uint64_t count64 = (uint64_t) end_j - (uint64_t) start_i + 1;
    uint64_t max_unpack = (1024ULL * 1024ULL - sizeof(VarMulti)) / sizeof(CVar);
    if (UNLIKELY(count64 == 0 || count64 > 2147483647ULL || count64 > max_unpack)) {
        FL_RAISE_HINT(_S, "too many results to unpack");
    }
    uint32_t count = (uint32_t) count64;
    CVar multi = FlAllocMulti(_S, count);
    uint32_t i;
    for (i = 0; i < count; ++i) {
        multi.data_.m->vars[i] = FlGetTableIntFn(tbl, (int64_t) ((uint64_t) start_i + (uint64_t) i) FL_HINT_PASS);
    }
    return multi;
}

#define FlTableUnpack(...) FlTableUnpackFn(__VA_ARGS__ FL_HINT_ARGS)

#define GET_TABLE_ENTRY(tbl, idx, k, v)                                                                                                                                                                \
    do {                                                                                                                                                                                               \
        VarTable *__gt = (tbl).data_.t;                                                                                                                                                                \
        uint32_t __gi = (idx);                                                                                                                                                                         \
        uint32_t __spec_cnt = __gt->spec_count;                                                                                                                                                        \
        if (LIKELY(__gi < __spec_cnt)) {                                                                                                                                                               \
            (k) = __gt->spec_keys[__gi];                                                                                                                                                               \
            (v) = __gt->spec_vals[__gi];                                                                                                                                                               \
        } else {                                                                                                                                                                                       \
            __gi -= __spec_cnt;                                                                                                                                                                        \
            if (__gi < __gt->arr_size_) {                                                                                                                                                              \
                (k).type_ = VAR_INT;                                                                                                                                                                   \
                (k).flag_ = 0;                                                                                                                                                                         \
                (k).data_.i = (int64_t) __gi + 1;                                                                                                                                                      \
                (v) = __gt->arr_[__gi];                                                                                                                                                                \
            } else {                                                                                                                                                                                   \
                __gi -= __gt->arr_size_;                                                                                                                                                               \
                if (UNLIKELY(__gi >= __gt->count_)) {                                                                                                                                                  \
                    (k).type_ = VAR_NIL;                                                                                                                                                               \
                    (v).type_ = VAR_NIL;                                                                                                                                                               \
                } else if (LIKELY(__gt->bucket_count_ == 0)) {                                                                                                                                         \
                    (k) = __gt->quick_data_[__gi].key;                                                                                                                                                 \
                    (v) = __gt->quick_data_[__gi].val;                                                                                                                                                 \
                } else {                                                                                                                                                                               \
                    uint32_t __gti_node_idx = __gt->active_list_[__gi];                                                                                                                                \
                    (k) = __gt->nodes_[__gti_node_idx].entry.key;                                                                                                                                      \
                    (v) = __gt->nodes_[__gti_node_idx].entry.val;                                                                                                                                      \
                }                                                                                                                                                                                      \
            }                                                                                                                                                                                          \
        }                                                                                                                                                                                              \
    } while (0)

#define FlFloorDivQuotient(a, b, q)                                                                                                                                                                    \
    do {                                                                                                                                                                                               \
        if (UNLIKELY((b) == (int64_t) -1)) {                                                                                                                                                           \
            (q) = (int64_t) ((uint64_t) 0 - (uint64_t) (int64_t) (a));                                                                                                                                 \
        } else {                                                                                                                                                                                       \
            (q) = (a) / (b);                                                                                                                                                                           \
            if (((a) ^ (b)) < 0 && (a) % (b) != 0) {                                                                                                                                                   \
                (q) -= 1;                                                                                                                                                                              \
            }                                                                                                                                                                                          \
        }                                                                                                                                                                                              \
    } while (0)

#define FlFloorDivInt(a, b, result)                                                                                                                                                                    \
    do {                                                                                                                                                                                               \
        int64_t __fl_a = (a);                                                                                                                                                                          \
        int64_t __fl_b = (b);                                                                                                                                                                          \
        if (UNLIKELY(__fl_b == 0)) {                                                                                                                                                                   \
            FL_RAISE(_S, "floor division by zero");                                                                                                                                                    \
        }                                                                                                                                                                                              \
        int64_t __fl_q;                                                                                                                                                                                \
        FlFloorDivQuotient(__fl_a, __fl_b, __fl_q);                                                                                                                                                    \
        (result) = __fl_q;                                                                                                                                                                             \
    } while (0)

#define FlModInt(a, b, result)                                                                                                                                                                         \
    do {                                                                                                                                                                                               \
        int64_t __fm_a = (a);                                                                                                                                                                          \
        int64_t __fm_b = (b);                                                                                                                                                                          \
        if (UNLIKELY(__fm_b == 0)) {                                                                                                                                                                   \
            FL_RAISE(_S, "modulo by zero");                                                                                                                                                            \
        }                                                                                                                                                                                              \
        int64_t __fm_r = UNLIKELY(__fm_b == (int64_t) -1) ? 0 : (__fm_a % __fm_b);                                                                                                                     \
        if (__fm_r != 0 && ((__fm_r < 0) != (__fm_b < 0))) {                                                                                                                                           \
            __fm_r += __fm_b;                                                                                                                                                                          \
        }                                                                                                                                                                                              \
        (result) = __fm_r;                                                                                                                                                                             \
    } while (0)

#define FlModFloat(a, b, result)                                                                                                                                                                       \
    do {                                                                                                                         ]=]
local embedded_chunk_13 = [=[                                                                      \
        double __fmf_a = (a);                                                                                                                                                                          \
        double __fmf_b = (b);                                                                                                                                                                          \
        (result) = __fmf_a - __fmf_b * floor(__fmf_a / __fmf_b);                                                                                                                                       \
    } while (0)

// Lua 5.4 pushnumint：d 能无损落进 int64 时返回 integer，否则保留 float
// （inf/-inf/nan/超出 [-2^63, 2^63) 均不报错，仍是 float）。
static inline CVar FlPushNumInt(double d) {
    CVar r;
    if (isfinite(d) && d >= -9223372036854775808.0 && d < 9223372036854775808.0) {
        r.type_ = VAR_INT;
        r.data_.i = (int64_t) d;
    } else {
        r.type_ = VAR_FLOAT;
        r.data_.f = d;
    }
    return r;
}

static inline CVar FlMathFloor(CVar v) {
    if (v.type_ == VAR_INT) return v;
    return FlPushNumInt(floor((double) v.data_.f));
}

static inline CVar FlMathCeil(CVar v) {
    if (v.type_ == VAR_INT) return v;
    return FlPushNumInt(ceil((double) v.data_.f));
}

// Lua 5.4 math.fmod：两整数走整数取模（0 报错、-1 特判为 0 避开溢出），
// 任一浮点恒返回 float（浮点除零是 NaN，不报错）。
static inline CVar FlMathFmodFn(CVar a, CVar b FL_HINT_PARAMS) {
    CVar r;
    if (a.type_ == VAR_INT && b.type_ == VAR_INT) {
        int64_t d = b.data_.i;
        if (d == 0) {
            // 错误串结尾不能紧贴右圆括号：本头文件整体以 R 圆括号原始串内嵌进 c_gen，
            // 右圆括号紧跟双引号会提前终止原始串。
            FL_RAISE_HINT(_S, "bad argument #2 to 'fmod': zero divisor");
        }
        r.type_ = VAR_INT;
        r.data_.i = (d == -1) ? 0 : a.data_.i % d;
        return r;
    }
    r.type_ = VAR_FLOAT;
    r.data_.f = fmod(CVAR_TO_DOUBLE(a), CVAR_TO_DOUBLE(b));
    return r;
}

#define FlMathFmod(...) FlMathFmodFn(__VA_ARGS__ FL_HINT_ARGS)

// Lua 5.4 math.modf：整数部分向零取整并按 pushnumint 决定 int/float，
// 无小数部分（整数值或 inf）时小数部分为 +0.0。
static inline CVar FlMathModf(CVar v) {
    double n;
    double ip;
    double fp;
    CVar r;
    r = FlAllocMulti(_S, 2);
    if (v.type_ == VAR_INT) {
        r.data_.m->vars[0] = v;
        r.data_.m->vars[1] = (CVar) {.type_ = VAR_FLOAT, .data_.f = 0.0};
        return r;
    }
    n = (double) v.data_.f;
    ip = (n < 0) ? ceil(n) : floor(n);
    fp = (n == ip) ? 0.0 : n - ip;
    r.data_.m->vars[0] = FlPushNumInt(ip);
    r.data_.m->vars[1] = (CVar) {.type_ = VAR_FLOAT, .data_.f = fp};
    return r;
}

static inline double FlMathLdexp(double value, int64_t exponent) {
    if (exponent > 2147483647LL) exponent = 2147483647LL;
    if (exponent < (-2147483647LL - 1)) exponent = (-2147483647LL - 1);
    return ldexp(value, (int) exponent);
}

static inline int64_t FlRandomInt64(void) {
    uint64_t value = 0;
    for (int i = 0; i < 5; ++i) {
        value = (value << 15) | (uint64_t) (rand() & 0x7fff);
    }
    return (int64_t) value;
}

// 整数 for 步进：用无符号加法探测有符号溢出。溢出返回 0 且不改 *ctrl
//（避免 maxinteger++ 变成 mininteger 后死循环）。continue 仍走 for 的 incr 子句。
static inline int FlForIntAdvance(int64_t *ctrl, int64_t step) {
    int64_t cur = *ctrl;
    int64_t next = (int64_t) ((uint64_t) cur + (uint64_t) step);
    if ((cur ^ step) >= 0 && (next ^ cur) < 0) return 0;
    *ctrl = next;
    return 1;
}

// Lua 5.4 forlimit：无法落入 int64 时按符号裁成 min/max integer；NaN 与负无穷同样处理。
// 返回 1 表示整段跳过。
static inline int FlForLimitToInt(double flim, int64_t step, int64_t *out) {
    int64_t p = 0;
    if (FlDoubleFitsInt64(flim, &p)) {
        *out = p;
        return 0;
    }
    if (!isfinite(flim)) {
        if (flim > 0.0) {
            if (step < 0) return 1;
            *out = INT64_MAX;
            return 0;
        }
        if (step > 0) return 1;
        *out = INT64_MIN;
        return 0;
    }
    if (flim >= FL_INT64_FLOAT_EXCL) {
        if (step < 0) return 1;
        *out = INT64_MAX;
        return 0;
    }
    if (flim < (double) INT64_MIN) {
        if (step > 0) return 1;
        *out = INT64_MIN;
        return 0;
    }
    *out = step > 0 ? (int64_t) floor(flim) : (int64_t) ceil(flim);
    return 0;
}

#define FlToIntChecked(v, result)                                                                                                                                                                      \
    do {                                                                                                                                                                                               \
        if (!FlDoubleFitsInt64((double) (v), &(result))) {                                                                                                                                             \
            FL_RAISE(_S, "number has no integer representation");                                                                                                                                      \
        }                                                                                                                                                                                              \
    } while (0)

#define FlShiftIntImpl(a, b, result, _right)                                                                                                                                                           \
    do {                                                                                                                                                                                               \
        int64_t __sh_a = (a);                                                                                                                                                                          \
        int64_t __sh_b = (b);                                                                                                                                                                          \
        if (UNLIKELY(__sh_b >= 64 || __sh_b <= -64)) {                                                                                                                                                 \
            (result) = (int64_t) 0;                                                                                                                                                                    \
        } else if (__sh_b >= 0) {                                                                                                                                                                      \
            (result) = (int64_t) ((_right) ? ((uint64_t) __sh_a >> __sh_b) : ((uint64_t) __sh_a << __sh_b));                                                                                           \
        } else {                                                                                                                                                                                       \
            (result) = (int64_t) ((_right) ? ((uint64_t) __sh_a << (-__sh_b)) : ((uint64_t) __sh_a >> (-__sh_b)));                                                                                     \
        }                                                                                                                                                                                              \
    } while (0)

#define FlLShiftInt(a, b, result) FlShiftIntImpl(a, b, result, 0)

#define FlRShiftInt(a, b, result) FlShiftIntImpl(a, b, result, 1)

#define FlLenInt(v, result)                                                                                                                                                                            \
    do {                                                                                                                                                                                               \
        CVar __fl_v = (v);                                                                                                                                                                             \
        if (LIKELY(__fl_v.type_ == VAR_STRING)) {                                                                                                                                                      \
            (result) = (int64_t) STR_SIZE(__fl_v.data_.s);                                                                                                                                             \
        } else if (UNLIKELY(__fl_v.type_ == VAR_STRINGID)) {                                                                                                                                           \
            (result) = (int64_t) STR_SIZE((VarString *) __fl_v.data_.i);                                                                                                                               \
        } else if (UNLIKELY(__fl_v.type_ == VAR_TABLE)) {                                                                                                                                              \
            (result) = (int64_t) FlGetTableSeqLen(__fl_v.data_.t);                                                                                                                                     \
        } else {                                                                                                                                                                                       \
            FL_RAISE(_S, "attempt to get length of a non-string/table value");                                                                                                                         \
            (result) = 0;                                                                                                                                                                              \
        }                                                                                                                                                                                              \
    } while (0)

// 获取本 State 的日志级别（由 C++ 侧初始化和设置）
// 返回值: 0=Trace, 1=Debug, 2=Info, 3=Warn, 4=Error, 5=Critical, 6=Off
// 使用函数而非全局变量，避免 Windows DLL 导入需要 __declspec(dllimport) 的问题
extern int GetLogLevel(State *s);

// C++ 日志函数声明（供宏调用）
void FakeluaLogLua(State *s, int level, CVar msg, const char *file, int line, const char *fname);

// 日志级别常量（与 C++ LogLevel 枚举一致）
enum {
    FAKELUA_LOGLEVEL_TRACE = 0,
    FAKELUA_LOGLEVEL_DEBUG = 1,
    FAKELUA_LOGLEVEL_INFO = 2,
    FAKELUA_LOGLEVEL_WARN = 3,
    FAKELUA_LOGLEVEL_ERROR = 4,
    FAKELUA_LOGLEVEL_CRITICAL = 5,
    FAKELUA_LOGLEVEL_OFF = 6,
};

// 日志级别检查宏：先检查级别，只有启用时才调用 C++ 函数
// 这样 log.debug(expensive_func()) 在级别禁用时完全不会执行 expensive_func()
#define FAKELUA_LOG_CHECK(level) ((level) >= GetLogLevel(_S))

// 日志宏：级别检查 + 调用 C++ 日志函数
// 参数 msg 只在级别启用时才会被求值
#define FAKELUA_LOG_TRACE(msg, file, line, fname)                                                                                                                                                      \
    do {                                                                                                                                                                                               \
        if (FAKELUA_LOG_CHECK(FAKELUA_LOGLEVEL_TRACE)) FakeluaLogLua(_S, FAKELUA_LOGLEVEL_TRACE, msg, file, line, fname);                                                                              \
    } while (0)
#define FAKELUA_LOG_DEBUG(msg, file, line, fname)                                                                                                                                                      \
    do {                                                                                                                                                                                               \
        if (FAKELUA_LOG_CHECK(FAKELUA_LOGLEVEL_DEBUG)) FakeluaLogLua(_S, FAKELUA_LOGLEVEL_DEBUG, msg, file, line, fname);                                                                              \
    } while (0)
#define FAKELUA_LOG_INFO(msg, file, line, fname)                                                                                                                                                       \
    do {                                                                                                                                                                                               \
        if (FAKELUA_LOG_CHECK(FAKELUA_LOGLEVEL_INFO)) FakeluaLogLua(_S, FAKELUA_LOGLEVEL_INFO, msg, file, line, fname);                                                                                \
    } while (0)
#define FAKELUA_LOG_WARN(msg, file, line, fname)                                                                                                                                                       \
    do {                                                                                                                                                                                               \
        if (FAKELUA_LOG_CHECK(FAKELUA_LOGLEVEL_WARN)) FakeluaLogLua(_S, FAKELUA_LOGLEVEL_WARN, msg, file, line, fname);                                                                                \
    } while (0)
#define FAKELUA_LOG_ERROR(msg, file, line, fname)                                                                                                                                                      \
    do {                                                                                                                                                                                               \
        if (FAKELUA_LOG_CHECK(FAKELUA_LOGLEVEL_ERROR)) FakeluaLogLua(_S, FAKELUA_LOGLEVEL_ERROR, msg, file, line, fname);                                                                              \
    } while (0)
#define FAKELUA_LOG_CRITICAL(msg, file, line, fname)                                                                                                                                                   \
    do {                                                                                                                                                                                               \
        if (FAKELUA_LOG_CHECK(FAKELUA_LOGLEVEL_CRITICAL)) FakeluaLogLua(_S, FAKELUA_LOGLEVEL_CRITICAL, msg, file, line, fname);                                                                        \
    } while (0)
]=]
local embedded_runtime_header = embedded_chunk_1 .. embedded_chunk_2 .. embedded_chunk_3 .. embedded_chunk_4 .. embedded_chunk_5 .. embedded_chunk_6 .. embedded_chunk_7 .. embedded_chunk_8 .. embedded_chunk_9 .. embedded_chunk_10 .. embedded_chunk_11 .. embedded_chunk_12 .. embedded_chunk_13
-- END EMBEDDED RUNTIME

-- ── 编译入口 ──

local function compile_parts(source, runtime_header, source_name, opts)
    if source_name == nil then
        source_name = "<selfhost>"
    end
    local chunk = parse(tokenize(source))
    local resolved = resolve(chunk, opts)
    local ir = infer_specializations(chunk, resolved)
    return generate(chunk, resolved, runtime_header, source_name, opts, ir)
end

local function compile_source(source, runtime_header, source_name, opts)
    return table.concat(compile_parts(source, runtime_header, source_name, opts), "\n")
end

function compile_main(source, runtime_header, source_name, opts)
    return compile_source(source, runtime_header, source_name, opts)
end

-- 差分测试入口：成功返回 "OK"，失败返回携带错误短语的单字符串（不抛异常），
-- 供 test_selfhost (selfhost_parity) 与种子 CompileFile 逐文件比对接受/拒绝结论。
function compile_check(source, runtime_header, source_name, mode, version, roots)
    local opts = { mode = mode, version = version, roots = roots }
    local ok, result = pcall(compile_parts, source, runtime_header, source_name, opts)
    if not ok then
        return "ERR:" .. tostring(result)
    end
    return "OK"
end

-- AOT 胶水模板（与 cmd/main.cpp 的 kAotGlueMain 同一语义；两处各持一份，改一处须改另一处）。
local kGlueMain = [====[
#include "fakelua.h"
#include "jit/code_binding.h"
#include "jit/vm_function.h"
#include "native/table/native_table.h"
#include "state/state.h"
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <format>
#include <string>
#include <vector>

using namespace fakelua;

extern "C" {
typedef struct FlAotFunction {
    const char *lua_name;
    const void *addr;
    int params_count;
    int is_vararg;
} FlAotFunction;
extern const FlAotFunction __fakelua_aot_manifest[];
extern const unsigned int __fakelua_aot_manifest_count;
extern void *__fakelua_bind(void *, void *, void *, const char *, int64_t (*)(void *, const char *, size_t), void *, const void *, void *, int *, const bool *);
}

namespace {
std::atomic<bool> g_aot_exit_requested{false};
std::atomic<int> g_aot_exit_code{0};
int ReadAotEntryCode(State *s, const char *name) {
    int code = 0;
    Call(s, JIT_GCC, name, code);
    return code;
}
}// namespace

int main(int argc, char **argv) {
    std::vector<std::string> program_args;
    for (int i = 1; i < argc; ++i) program_args.emplace_back(argv[i]);
    StateConfig cfg;
    cfg.log_level = LogLevel::Warn;
    const FakeluaStateGuard guard{cfg};
    State *s = guard.GetState();
    s->SetProgramArgs(std::move(program_args));
    try {
        RegisterNativeFunction(s, "flua.set_exit", 0, true, [](State *state, CVar *args, int n) -> CVar {
            g_aot_exit_code.store(static_cast<int>(GetNativeIntArg(state, args, n, 0, 0)));
            g_aot_exit_requested.store(true);
            return NativeNil(state);
        });
        // flua.args()：兼容旧样例；新代码优先用 os.argc()/os.argv(i)/os.args()。
        // 与 cmd/main.cpp 的 kAotGlueMain 同一语义，改一处须改另一处。
        RegisterNativeFunction(s, "flua.args", 0, false, [](State *state, CVar *, int) -> CVar {
            const auto &pargs = state->GetProgramArgs();
            CVar tbl = table::TableHelper::CreateTable(state);
            for (size_t i = 0; i < pargs.size(); ++i) {
                table::TableHelper::SetTableInt(state, tbl, static_cast<int64_t>(i + 1), inter::NativeToFakeluaString(state, pargs[i]));
            }
            return tbl;
        });
        (void) BindGeneratedCode(reinterpret_cast<void *>(&__fakelua_bind), s, JIT_GCC, "<aot>");
        const uint64_t anon_seq = s->NextAnonFnSeq();
        const void *init_addr = nullptr;
        for (unsigned i = 0; i < __fakelua_aot_manifest_count; ++i) {
            const auto &e = __fakelua_aot_manifest[i];
            const std::string vm_name = std::string_view(e.lua_name).starts_with("__fl_func_")
                                              ? std::format("{}#{}", e.lua_name, anon_seq)
                                              : std::string(e.lua_name);
            s->GetVM().RegisterFunction(VmFunction(vm_name, e.params_count, JIT_GCC,
                                                    const_cast<void *>(e.addr), JITHandlePtr{}, e.is_vararg != 0));
            if (std::strcmp(e.lua_name, "__fakelua_init") == 0) init_addr = e.addr;
        }
        if (init_addr) {
            State::ConstAllocScope const_alloc(s);
            inter::DispatchCall(s, const_cast<void *>(init_addr), nullptr, 0, JIT_GCC);
        }
        if (!HasEntryFunction(s, JIT_GCC, "main.init")) {
            std::fprintf(stderr, "aot: entry 'main.init' not found (script must define package \"main\" with function init)\n");
            return 1;
        }
        const int init_code = ReadAotEntryCode(s, "main.init");
        if (init_code != 0) {
            std::fprintf(stderr, "aot: init returned %d, exit\n", init_code);
            return init_code;
        }
        int exit_code = 0;
        if (HasEntryFunction(s, JIT_GCC, "main.update")) {
            while (!g_aot_exit_requested.load()) {
                const int update_code = ReadAotEntryCode(s, "main.update");
                if (update_code != 0) {
                    exit_code = update_code;
                    break;
                }
            }
        }
        if (exit_code == 0 && g_aot_exit_requested.load()) exit_code = g_aot_exit_code.load();
        if (HasEntryFunction(s, JIT_GCC, "main.fini")) {
            (void) ReadAotEntryCode(s, "main.fini");
        }
        return exit_code;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "aot: %s\n", e.what());
        return 1;
    }
}
]====]

function glue_main()
    return kGlueMain
end

local function read_all(path)
    local f = io.open(path, "r")
    if f == nil then
        return nil
    end
    local content = f:read("*a")
    f:close()
    if content == nil then
        content = ""
    end
    return content
end

local function write_all(path, content)
    local f = io.open(path, "w")
    if f == nil then
        return false
    end
    f:write(content)
    f:close()
    return true
end

-- 从运行时头同目录（包内 include/）或仓库 include/fakelua.h 读版本号，供 _VERSION 折叠
local function detect_version(hdrp, version_override)
    if version_override ~= nil and version_override ~= "" then
        return version_override
    end
    -- 内嵌运行时头或空目录旁无 fakelua.h：先 os.isfile 再读，避免 io.open ERROR 日志。
    local dir = nil
    if hdrp ~= nil and hdrp ~= "" and hdrp ~= "<embedded>" then
        dir = string.match(hdrp, "^(.*)/[^/]+$")
    end
    local candidates = {}
    if dir ~= nil then
        candidates[#candidates + 1] = dir .. "/fakelua.h"
        candidates[#candidates + 1] = dir .. "/../../include/fakelua.h"
    end
    candidates[#candidates + 1] = "include/fakelua.h"
    for i = 1, #candidates do
        local path = candidates[i]
        if os.isfile(path) then
            local content = read_all(path)
            if content ~= nil then
                local ver = string.match(content, "FAKELUA_VERSION_STRING%s+\"(.-)\"")
                if ver ~= nil then
                    return ver
end
            end
        end
    end
    return nil
end

-- 符号清单文件：每行 "<kind> <name>"（kind=func|value|root），# 开头为注释
local function read_symbols(path)
    local content = read_all(path)
    if content == nil then
        return nil
    end
    local symbols = {}
    for line in string.gmatch(content, "[^\n]+") do
        local kind, name = string.match(line, "^%s*(%S+)%s+(%S+)%s*$")
        if kind ~= nil and string.sub(line, 1, 1) ~= "#" then
            symbols[name] = kind
        end
    end
    return symbols
end


-- 纯 Lua 编译驱动：生成 C 后在本进程内调用 gcc/tcc 编译链接（最终形态的驱动部分）。
-- 依赖清单格式与 fakelua_aot_deps.txt 一致（LIBRARY/INCLUDE_DIR/DEFINE/LIBFLAG 行），
-- 相对路径以清单文件所在目录为基准（包内清单在包根，构建树清单为绝对路径）。
-- 单 exe 形态：compiler_v1/v2 末尾可带 FLSDK001 载荷（tar：lib/*.a + 头 + deps）。
-- --deps 未设时从自身 exe 解出 SDK；链接出的下一代 exe 会继承同一载荷。

local function shell_quote(s)
    return "'" .. string.gsub(s, "'", "'\\''") .. "'"
end

local function run_cmd(cmd)
    print(cmd)
    local ok = os.execute(cmd)
    return ok ~= nil and ok ~= false
end

local function read_u64_le(bytes)
    local n = 0
    local base = 1
    local i = 1
    while i <= 8 do
        n = n + string.byte(bytes, i) * base
        base = base * 256
        i = i + 1
    end
    return n
end

local function self_exe_path()
    -- 必须在本进程内解析：io.popen("readlink /proc/self/exe") 会落到子进程自身。
    local path = os.canonical("/proc/self/exe")
    if path == nil or path == "" then
        return nil
    end
    return path
end

-- 读取 exe 末尾 FLSDK001 载荷信息：返回 payload_size, payload_offset；失败返回 nil。
local function sdk_trailer_info(exe_path)
    local f = io.open(exe_path, "rb")
    if f == nil then
        return nil
    end
    local sz = f:seek("end")
    if sz == nil or sz < 16 then
        f:close()
        return nil
    end
    f:seek("set", sz - 8)
    local magic = f:read(8)
    if magic ~= "FLSDK001" then
        f:close()
        return nil
    end
    f:seek("set", sz - 16)
    local size_bytes = f:read(8)
    f:close()
    if size_bytes == nil or #size_bytes ~= 8 then
        return nil
    end
    local payload_size = read_u64_le(size_bytes)
    if payload_size <= 0 or payload_size + 16 > sz then
        return nil
    end
    return payload_size, sz - 16 - payload_size
end

-- 从 self exe 解出 SDK 到 dest_dir，返回 dest_dir/fakelua_aot_deps.txt 路径或 nil。
local function extract_embedded_sdk(exe_path, dest_dir)
    local payload_size, payload_off = sdk_trailer_info(exe_path)
    if payload_size == nil then
        print("selfhost driver: no embedded FLSDK001 sdk in " .. exe_path)
        return nil
    end
    if not run_cmd("mkdir -p " .. shell_quote(dest_dir)) then
        return nil
    end
    local tar_path = dest_dir .. "/.sdk.tar"
    -- 用 dd 按偏移抽出载荷，避免 Lua 读数百 MB。
    local dd = "dd if=" .. shell_quote(exe_path) .. " of=" .. shell_quote(tar_path) ..
        " bs=1M iflag=skip_bytes,count_bytes skip=" .. tostring(payload_off) ..
        " count=" .. tostring(payload_size) .. " status=none"
    if not run_cmd(dd) then
        print("selfhost driver: failed to extract sdk tar from " .. exe_path)
        return nil
    end
    if not run_cmd("tar -xf " .. shell_quote(tar_path) .. " -C " .. shell_quote(dest_dir)) then
        print("selfhost driver: failed to untar sdk")
        return nil
    end
    os.execute("rm -f " .. shell_quote(tar_path))
    local deps = dest_dir .. "/fakelua_aot_deps.txt"
    local check = io.open(deps, "r")
    if check == nil then
        print("selfhost driver: extracted sdk missing fakelua_aot_deps.txt")
        return nil
    end
    check:close()
    return deps
end

-- 把 src exe 的 FLSDK001 载荷追加到 dst exe（先剥掉 dst 旧载荷）。
local function propagate_embedded_sdk(src_exe, dst_exe)
    local payload_size, payload_off = sdk_trailer_info(src_exe)
    if payload_size == nil then
        print("selfhost driver: cannot propagate sdk; source has no FLSDK001: " .. src_exe)
        return false
    end
    local trailer_len = payload_size + 16
    -- 若 dst 已有载荷，先剥离
    local dst_payload_size = sdk_trailer_info(dst_exe)
    if dst_payload_size ~= nil then
        local f = io.open(dst_exe, "rb")
        if f == nil then
            return false
        end
        local sz = f:seek("end")
        f:close()
        local keep = sz - dst_payload_size - 16
        if keep > 0 then
            if not run_cmd("head -c " .. tostring(keep) .. " " .. shell_quote(dst_exe) .. " > " .. shell_quote(dst_exe .. ".strip") ) then
                return false
            end
            if not run_cmd("mv " .. shell_quote(dst_exe .. ".strip") .. " " .. shell_quote(dst_exe)) then
                return false
            end
            os.execute("chmod +x " .. shell_quote(dst_exe))
        end
    end
    local cmd = "tail -c " .. tostring(trailer_len) .. " " .. shell_quote(src_exe) .. " >> " .. shell_quote(dst_exe)
    if not run_cmd(cmd) then
        print("selfhost driver: failed to append sdk trailer to " .. dst_exe)
        return false
    end
    return true
end

local function build_executable(prog_path, glue_path, exe_path, deps_path, workdir, driver)
    local deps_content = read_all(deps_path)
    if deps_content == nil then
        print("selfhost driver: cannot read deps " .. tostring(deps_path))
        return false
    end
    local deps_dir = string.match(deps_path, "^(.*)/[^/]+$")
    if deps_dir == nil then
        deps_dir = "."
    end
    local includes = {}
    local defines = {}
    local libs = {}
    local libflags = {}
    local n_includes = 0
    local n_defines = 0
    local n_libs = 0
    local n_libflags = 0
    -- 不用 string.gmatch 迭代：自举 AOT 路径下偶发非 string 元素；按字节扫行更稳。
    local pos = 1
    local deps_len = string.len(deps_content)
    while pos <= deps_len do
        local nl = string.find(deps_content, "\n", pos, true)
        local line
        if nl == nil then
            line = string.sub(deps_content, pos)
            pos = deps_len + 1
        else
            line = string.sub(deps_content, pos, nl - 1)
            pos = nl + 1
        end
        if string.sub(line, -1) == "\r" then
            line = string.sub(line, 1, string.len(line) - 1)
        end
        local eq = string.find(line, "=", 1, true)
        if eq ~= nil then
            local key = string.sub(line, 1, eq - 1)
            local value = string.sub(line, eq + 1)
            if key ~= "" and value ~= "" then
                if key == "LIBRARY" then
                    n_libs = n_libs + 1
                    if string.sub(value, 1, 1) == "/" then
                        libs[n_libs] = value
                    else
                        libs[n_libs] = deps_dir .. "/" .. value
                    end
                elseif key == "INCLUDE_DIR" then
                    n_includes = n_includes + 1
                    if string.sub(value, 1, 1) == "/" then
                        includes[n_includes] = value
                    else
                        includes[n_includes] = deps_dir .. "/" .. value
                    end
                elseif key == "DEFINE" then
                    n_defines = n_defines + 1
                    defines[n_defines] = value
                elseif key == "LIBFLAG" then
                    n_libflags = n_libflags + 1
                    libflags[n_libflags] = value
end
            end
        end
    end
    if n_libs == 0 then
        print("selfhost driver: no LIBRARY entries in " .. deps_path)
        return false
    end
    if driver == nil then
        driver = {}
    end
    local toolchain = driver.toolchain
    if toolchain == nil or toolchain == "" then
        toolchain = "gcc"
    end
    local cc = driver.cc
    local cxx = driver.cxx
    if toolchain == "tcc" then
        if cc == nil or cc == "" then
            cc = "tcc"
        end
    elseif cc == nil or cc == "" then
        cc = "gcc"
    end
    if cxx == nil or cxx == "" then
        cxx = "g++"
    end
    if not run_cmd("mkdir -p " .. shell_quote(workdir)) then
        return false
    end
    local prog_o = workdir .. "/prog.o"
    local glue_o = workdir .. "/glue.o"
    if not run_cmd(cc .. " -O1 -DFAKELUA_JIT_TYPE=1 -c " .. shell_quote(prog_path) .. " -o " .. shell_quote(prog_o)) then
        print("selfhost driver: C compile failed (workdir kept: " .. workdir .. ")")
        return false
    end
    local glue_cmd = cxx .. " -O1 -std=c++23"
    for i = 1, n_defines do
        glue_cmd = glue_cmd .. " -D" .. defines[i]
    end
    for i = 1, n_includes do
        glue_cmd = glue_cmd .. " -I" .. shell_quote(includes[i])
    end
    glue_cmd = glue_cmd .. " -c " .. shell_quote(glue_path) .. " -o " .. shell_quote(glue_o)
    if not run_cmd(glue_cmd) then
        print("selfhost driver: glue compile failed (workdir kept: " .. workdir .. ")")
        return false
    end
    local link_cmd = cxx .. " -O1 -pthread " .. shell_quote(glue_o) .. " " .. shell_quote(prog_o)
    local grouped = driver.no_start_group ~= true
    if grouped then
        link_cmd = link_cmd .. " -Wl,--start-group"
    end
    for i = 1, n_libs do
        link_cmd = link_cmd .. " " .. shell_quote(libs[i])
    end
    if grouped then
        link_cmd = link_cmd .. " -Wl,--end-group"
    end
    for i = 1, n_libflags do
        link_cmd = link_cmd .. " " .. libflags[i]
    end
    link_cmd = link_cmd .. " -o " .. shell_quote(exe_path)
    if not run_cmd(link_cmd) then
        print("selfhost driver: link failed (workdir kept: " .. workdir .. ")")
        return false
    end
    if driver.keep_work ~= true then
        os.execute("rm -rf " .. shell_quote(workdir))
    end
    return true
end

-- CLI：命名选项与位置参数。程序启动参数经 os.argc()/os.argv(i) 读取（State::SetProgramArgs）。
-- 用法：
--   compiler [options] <in.lua> <out.c>
--   compiler <in.lua> <out.c> [glue-out] [runtime-hdr] [exe] [deps]
-- 选项：--in --out --runtime-hdr --glue-out --exe --deps --mode --version
--       --symbols --toolchain --cc --cxx --workdir --keep-work --no-start-group
-- 空串位置参数视为未传（例如 "" 跳过 runtime-hdr）。
local function parse_cli()
    local n = os.argc()
    local inp = nil
    local outp = nil
    local hdrp = nil
    local gluep = nil
    local exep = nil
    local depsp = nil
    local mode = nil
    local version = nil
    local symbols = nil
    local toolchain = nil
    local cc = nil
    local cxx = nil
    local workdir = nil
    local keep_work = false
    local no_start_group = false
    local positional = {}
    local npos = 0
    local i = 1
    while i <= n do
        local a = os.argv(i)
        if a == nil then
            break
        end
        if a == "--keep-work" then
            keep_work = true
            i = i + 1
        elseif a == "--no-start-group" then
            no_start_group = true
            i = i + 1
        elseif string.sub(a, 1, 2) == "--" then
            local eq = string.find(a, "=", 1, true)
            local key = a
            local val = nil
            if eq ~= nil then
                key = string.sub(a, 1, eq - 1)
                val = string.sub(a, eq + 1)
            else
                i = i + 1
                val = os.argv(i)
                if val == nil then
                    print("selfhost compiler: missing value for " .. key)
                    return nil
end
            end
            if key == "--in" then
                inp = val
            elseif key == "--out" then
                outp = val
            elseif key == "--runtime-hdr" then
                hdrp = val
            elseif key == "--glue-out" then
                gluep = val
            elseif key == "--exe" then
                exep = val
            elseif key == "--deps" then
                depsp = val
            elseif key == "--mode" then
                mode = val
            elseif key == "--version" then
                version = val
            elseif key == "--symbols" then
                symbols = val
            elseif key == "--toolchain" then
                toolchain = val
            elseif key == "--cc" then
                cc = val
            elseif key == "--cxx" then
                cxx = val
            elseif key == "--workdir" then
                workdir = val
            else
                print("selfhost compiler: unknown option " .. key)
                return nil
            end
            i = i + 1
        else
            npos = npos + 1
            positional[npos] = a
            i = i + 1
        end
    end
    if inp == nil and npos >= 1 then
        inp = positional[1]
    end
    if outp == nil and npos >= 2 then
        outp = positional[2]
    end
    if gluep == nil and npos >= 3 then
        gluep = positional[3]
    end
    if hdrp == nil and npos >= 4 then
        hdrp = positional[4]
    end
    if exep == nil and npos >= 5 then
        exep = positional[5]
    end
    if depsp == nil and npos >= 6 then
        depsp = positional[6]
    end
    if hdrp == "" then
        hdrp = nil
    end
    if gluep == "" then
        gluep = nil
    end
    if exep == "" then
        exep = nil
    end
    if depsp == "" then
        depsp = nil
    end
    return {
        inp = inp,
        outp = outp,
        hdrp = hdrp,
        gluep = gluep,
        exep = exep,
        depsp = depsp,
        mode = mode,
        version = version,
        symbols = symbols,
        toolchain = toolchain,
        cc = cc,
        cxx = cxx,
        workdir = workdir,
        keep_work = keep_work,
        no_start_group = no_start_group,
    }
end

function init()
    local cli = parse_cli()
    if cli == nil then
        return 1
    end
    local inp = cli.inp
    local outp = cli.outp
    local hdrp = cli.hdrp
    local gluep = cli.gluep
    local exep = cli.exep
    local depsp = cli.depsp
    if inp == nil or outp == nil then
        print("selfhost compiler: usage: compiler [options] <in.lua> <out.c> [glue-out] [runtime-hdr] [exe] [deps]")
        return 1
    end
    local source = read_all(inp)
    if source == nil then
        print("selfhost compiler: cannot read " .. inp)
        return 1
    end
    local hdr = nil
    local hdr_for_version = hdrp
    if hdrp ~= nil then
        hdr = read_all(hdrp)
        if hdr == nil then
            print("selfhost compiler: cannot read runtime header " .. hdrp)
            return 1
        end
    else
        hdr = embedded_runtime_header
        -- 不指向仓库相对路径，避免空目录下 detect_version 去试读不存在的文件
        hdr_for_version = "<embedded>"
    end
    local opts = {
        mode = cli.mode,
        version = detect_version(hdr_for_version, cli.version),
        symbols = nil,
    }
    local sym_path = cli.symbols
    if sym_path ~= nil then
        opts.symbols = read_symbols(sym_path)
        if opts.symbols == nil then
            print("selfhost compiler: cannot read symbols " .. sym_path)
            return 1
        end
    end
    opts.out_path = outp
    local ok, result = pcall(compile_parts, source, hdr, inp, opts)
    if not ok then
        print("compile error: " .. tostring(result))
        return 1
    end
    if type(result) == "table" and result.streamed then
        -- already written to outp
    else
        local of = io.open(outp, "w")
        if of == nil then
            print("selfhost compiler: cannot write " .. outp)
            return 1
        end
        for i = 1, #result do
            if i > 1 then
                of:write("\n")
            end
            of:write(result[i])
        end
        of:close()
    end
    local workdir = cli.workdir
    local glue_for_build = gluep
    local self_exe = nil
    local driver = {
        toolchain = cli.toolchain,
        cc = cli.cc,
        cxx = cli.cxx,
        keep_work = cli.keep_work,
        no_start_group = cli.no_start_group,
    }
    if exep ~= nil then
        if workdir == nil then
            workdir = outp .. ".work"
        end
        if glue_for_build == nil then
            glue_for_build = workdir .. "/glue.cpp"
        end
        os.execute("mkdir -p " .. shell_quote(workdir))
        if depsp == nil then
            self_exe = self_exe_path()
            if self_exe == nil then
                print("selfhost driver: cannot resolve /proc/self/exe for embedded sdk")
                return 1
            end
            local sdk_dir = workdir .. "/sdk"
            depsp = extract_embedded_sdk(self_exe, sdk_dir)
            if depsp == nil then
                print("selfhost driver: --deps unset and no embedded sdk; pass --deps or use embed_sdk.sh")
                return 1
            end
            print("selfhost driver: using embedded sdk from " .. self_exe)
        end
    end
    if glue_for_build ~= nil then
        if not write_all(glue_for_build, kGlueMain) then
            print("selfhost compiler: cannot write glue " .. glue_for_build)
            return 1
        end
    end
    if exep ~= nil then
        if not build_executable(outp, glue_for_build, exep, depsp, workdir, driver) then
            print("selfhost driver: failed to build " .. exep)
            return 1
        end
        -- 下一代也必须是单 exe：把本进程的 SDK 载荷传过去。
        if self_exe == nil then
            self_exe = self_exe_path()
        end
        if self_exe ~= nil and sdk_trailer_info(self_exe) ~= nil then
            if not propagate_embedded_sdk(self_exe, exep) then
                print("selfhost driver: built " .. exep .. " but failed to embed sdk trailer")
                return 1
            end
            print("selfhost driver: propagated embedded sdk to " .. exep)
        end
    end
    flua.set_exit(0)
    return 0
end
function update()
    return 0
end

function fini()
    return 0
end

