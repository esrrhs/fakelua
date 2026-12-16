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
        elseif at("FUNCTION") then
            return { parse_funcbody(advance()) }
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
            elseif at("LPAREN") or at("STRING") or at("FUNCTION") then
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
            if stmt.tag == "return" then
                stmts[#stmts + 1] = stmt
                break
            end
            if stmt.tag ~= "empty" then
                stmts[#stmts + 1] = stmt
            end
        end
        return stmts
    end

    local function parse_name_list()
        local names = {}
        while true do
            local t = expect("IDENTIFIER")
            names[#names + 1] = t.text
            -- attnamelist 的 <attr> 注解：解析后忽略（const 强制不在本编译器范围内）
            if at("LESS") then
                advance()
                expect("IDENTIFIER")
                expect("MORE")
            end
            if at("COMMA") then
                advance()
            else
                break
            end
        end
        return names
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
            local names = parse_name_list()
            local exps = {}
            if at("ASSIGN") then
                advance()
                exps = parse_explist()
            end
            local n = new_node("local", t)
            n.names = names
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
            if at("COLON") then
                error("Unsupported function name with method definition")
            end
            local func = parse_funcbody(t)
            local n = new_node("funcdef", first)
            n.parts = parts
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
            if nk ~= "EOF" and nk ~= "END" and nk ~= "ELSE" and nk ~= "ELSEIF" and nk ~= "UNTIL" and nk ~= "SEMICOLON" then
                exps = parse_explist()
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
            error("unsupported syntax: goto")
        elseif k == "GOTO_TAG" then
            error("unsupported syntax: label")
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
    local stmts = {}
    while not at("EOF") do
        local stmt = parse_stmt()
        if stmt.tag == "return" then
            error("unsupported file-level statement return, only local definitions and function definitions are allowed at file level")
        end
        if stmt.tag ~= "empty" then
            if stmt.tag ~= "local" and stmt.tag ~= "localfunc" and stmt.tag ~= "funcdef" then
                error("unsupported file-level statement " .. stmt.tag .. ", only local definitions and function definitions are allowed at file level")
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

local known_native_roots = {
    ["string"] = true, ["table"] = true, ["math"] = true, ["os"] = true,
    ["io"] = true, ["utf8"] = true, ["json"] = true, ["csv"] = true,
    ["xml"] = true, ["yaml"] = true, ["toml"] = true, ["ini"] = true,
    ["log"] = true, ["random"] = true, ["mysql"] = true, ["redis"] = true,
    ["http"] = true, ["net"] = true, ["timer"] = true, ["event"] = true,
    ["runtime"] = true, ["protobuf"] = true, ["serialize"] = true,
    ["sqlite"] = true, ["compress"] = true, ["crypto"] = true,
    ["container"] = true, ["process"] = true, ["flua"] = true,
}

local known_native_funcs = {
    ["print"] = true, ["pairs"] = true, ["ipairs"] = true, ["next"] = true,
    ["select"] = true, ["tostring"] = true, ["tonumber"] = true,
    ["type"] = true, ["pcall"] = true, ["xpcall"] = true, ["error"] = true,
    ["assert"] = true, ["load"] = true, ["loadstring"] = true,
    ["dofile"] = true, ["collectgarbage"] = true,
}

local function resolve(chunk)
    local next_binding_id = 0
    local next_func_seq = 0
    local used_cnames = {}
    local all_funcs = {}
    local file_funcs = {}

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
                    return { kind = "upvalue", index = idx }
                end
            end
            cur = cur.parent
        end
        return nil
    end

    local function resolve_ident(ctx, node, is_write)
        local ref = resolve_name(ctx, node.name)
        if ref == nil then
            if known_native_funcs[node.name] then
                node.ref = { kind = "native", name = node.name }
                return node.ref
            end
            if known_native_roots[node.name] then
                node.ref = { kind = "nativeroot", name = node.name }
                return node.ref
            end
            error("SemanticAnalysis check failed, unknown variable '" .. node.name .. "'; fakelua has no implicit globals, declare it with 'local' first at " .. tostring(node.line) .. ":" .. tostring(node.col))
        end
        if is_write then
            if ref.kind == "filelocal" then
                error("cannot reassign file-level constant '" .. node.name .. "' at " .. tostring(node.line) .. ":" .. tostring(node.col))
            end
            if ref.kind == "filefunc" then
                error("cannot reassign file-level function '" .. node.name .. "' at " .. tostring(node.line) .. ":" .. tostring(node.col))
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
        for i = 1, #funcnode.params do
            local b = new_binding(funcnode.params[i], "param")
            b.funcnode = nil
            ctx.scopes[1][funcnode.params[i]] = b
            info.params[#info.params + 1] = b
        end
        walk_block(ctx, funcnode.block, false)
        return ctx
    end

    local function walk_block_scoped(ctx, stmts)
        ctx.scopes[#ctx.scopes + 1] = {}
        walk_block(ctx, stmts, false)
        ctx.scopes[#ctx.scopes] = nil
    end

    walk_block = function(ctx, stmts, new_scope)
        if new_scope then
            ctx.scopes[#ctx.scopes + 1] = {}
        end
        for i = 1, #stmts do
            walk_stmt(ctx, stmts[i])
        end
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
            walk_exp(ctx, node.func)
            for i = 1, #node.args do
                walk_exp(ctx, node.args[i])
            end
            check_call_arity(node)
        elseif tag == "func" then
            walk_function(ctx, node)
        elseif tag == "table" then
            for i = 1, #node.fields do
                local f = node.fields[i]
                if f.key ~= nil then
                    walk_exp(ctx, f.key)
                end
                walk_exp(ctx, f.value)
            end
        elseif tag == "binop" then
            walk_exp(ctx, node.l)
            walk_exp(ctx, node.r)
        elseif tag == "unop" then
            walk_exp(ctx, node.e)
        elseif tag == "vararg" then
            if ctx.vararg_binding == nil and not ctx.is_chunk then
                -- chunk ctx 没有 vararg（文件级不可能是 vararg 函数）
                if not ctx.funcnode.vararg then
                    error("cannot use '...' outside a vararg function at " .. tostring(node.line) .. ":" .. tostring(node.col))
                end
            end
        elseif tag == "number" or tag == "string" or tag == "nil" or tag == "true" or tag == "false" then
            -- 字面量无引用要解析
        else
            error("unsupported expression " .. tostring(tag))
        end
    end

    walk_stmt = function(ctx, stmt)
        local tag = stmt.tag
        if tag == "local" then
            for i = 1, #stmt.exps do
                walk_exp(ctx, stmt.exps[i])
            end
            stmt.bindings = {}
            local scope = ctx.scopes[#ctx.scopes]
            if ctx.is_chunk then
                for i = 1, #stmt.names do
                    local b = new_binding(stmt.names[i], "filelocal")
                    ctx.file_scope[stmt.names[i]] = b
                    stmt.bindings[#stmt.bindings + 1] = b
                end
            else
                for i = 1, #stmt.names do
                    local b = new_binding(stmt.names[i], "local")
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
            stmt.func.display_name = stmt.name
            walk_function(ctx, stmt.func)
        elseif tag == "funcdef" then
            if ctx.is_chunk then
                walk_function(ctx, stmt.func)
            else
                stmt.func.display_name = table.concat(stmt.parts, ".")
                walk_function(ctx, stmt.func)
                local dotted = table.concat(stmt.parts, ".")
                local target = { tag = "ident", name = stmt.parts[1], line = stmt.line, col = stmt.col }
                if #stmt.parts == 1 then
                    resolve_ident(ctx, target, true)
                    stmt.target_ref = target
                else
                    local obj = target
                    resolve_ident(ctx, obj, false)
                    for i = 2, #stmt.parts - 1 do
                        local f = { tag = "field", obj = obj, name = stmt.parts[i], line = stmt.line, col = stmt.col }
                        obj = f
                    end
                    local last = { tag = "field", obj = obj, name = stmt.parts[#stmt.parts], line = stmt.line, col = stmt.col }
                    stmt.target_obj = obj
                    stmt.target_last = last
                end
                stmt.dotted_name = dotted
            end
        elseif tag == "assign" then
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
            walk_block(ctx, stmt.block, false)
            walk_exp(ctx, stmt.cond)
            ctx.scopes[#ctx.scopes] = nil
            ctx.loop_depth = ctx.loop_depth - 1
        elseif tag == "do" then
            walk_block_scoped(ctx, stmt.block)
        elseif tag == "fornum" then
            walk_exp(ctx, stmt.init)
            walk_exp(ctx, stmt.limit)
            if stmt.step ~= nil then
                walk_exp(ctx, stmt.step)
            end
            ctx.scopes[#ctx.scopes + 1] = {}
            local b = new_binding(stmt.var, "local")
            ctx.scopes[#ctx.scopes][stmt.var] = b
            stmt.binding = b
            ctx.loop_depth = ctx.loop_depth + 1
            walk_block(ctx, stmt.block, false)
            ctx.loop_depth = ctx.loop_depth - 1
            ctx.scopes[#ctx.scopes] = nil
        elseif tag == "forin" then
            for i = 1, #stmt.exps do
                walk_exp(ctx, stmt.exps[i])
            end
            ctx.scopes[#ctx.scopes + 1] = {}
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
        elseif tag == "return" then
            for i = 1, #stmt.exps do
                walk_exp(ctx, stmt.exps[i])
            end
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

    -- chunk 上下文（文件级伪函数）
    local chunk_ctx = {
        parent = nil,
        scopes = { {} },
        upvalues = {},
        upvalue_by_binding = {},
        loop_depth = 0,
        is_chunk = true,
        funcnode = nil,
        file_scope = {},
    }
    chunk.ctx = chunk_ctx

    -- 预注册文件级函数（允许相互递归/前向引用），C 名按声明序分配
    for i = 1, #chunk.stmts do
        local stmt = chunk.stmts[i]
        if stmt.tag == "funcdef" then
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
-- ── 代码生成 ──
-- 输出完整 C 翻译单元：运行时头（原文）+ 全局/声明/实现/绑定/清单。
-- 只走通用 CVar 路径：不做数学参数特化与表结构特化（正确性优先）。
-- 代码严格按语句顺序发射到临时变量，保证求值顺序与 Lua 一致。

local function generate(chunk, resolved, runtime_header, source_name)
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

    local function c_escape(s)
        local out = { "\"" }
        for i = 1, #s do
            local b = string.byte(s, i)
            if b == 34 then
                out[#out + 1] = "\\\""
            elseif b == 92 then
                out[#out + 1] = "\\\\"
            elseif b >= 32 and b < 127 then
                out[#out + 1] = string.char(b)
            else
                out[#out + 1] = string.format("\\%03o", b)
            end
        end
        out[#out + 1] = "\""
        return table.concat(out)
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
        local gen_stmt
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
            elseif ref.kind == "native" then
                error("internal: native function '" .. ref.name .. "' used as a value")
            elseif ref.kind == "nativeroot" then
                error("internal: native module '" .. ref.name .. "' used as a value")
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
            if cur.tag ~= "ident" or cur.ref == nil or cur.ref.kind ~= "nativeroot" then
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
            if node.method ~= nil then
                local obj = gen_single(node.func)
                local ft = new_temp("flua_call")
                emit(ft .. " = FlGetTableStrId(" .. obj .. ", __fakelua_cache_sid_" .. tostring(intern(node.method)) .. ");")
                callee_frag = ft
                frags[#frags + 1] = obj
                append_frags(eval_args(node.args))
            elseif node.func.tag == "ident" and node.func.ref ~= nil and node.func.ref.kind == "filefunc" then
                local last_expand = #node.args > 0 and is_expandable(node.args[#node.args])
                if not last_expand then
                    direct_func = node.func.ref.func
                else
                    callee_frag = ref_fragment(node.func)
                end
                append_frags(eval_args(node.args))
            elseif node.func.tag == "ident" and node.func.ref ~= nil and node.func.ref.kind == "native" then
                named = node.func.ref.name
                append_frags(eval_args(node.args))
            elseif (node.func.tag == "field" or node.func.tag == "index") and native_chain_name(gen_chain_root(node.func)) ~= nil then
                named = native_chain_name(node.func)
                append_frags(eval_args(node.args))
            else
                callee_frag = gen_single(node.func)
                append_frags(eval_args(node.args))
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
                return "__fakelua_vararg_0"
            elseif tag == "paren" then
                return gen_single(node.e)
            elseif tag == "field" then
                local obj = gen_single(node.obj)
                local t = new_temp("flua_op")
                emit(t .. " = FlGetTableStrId(" .. obj .. ", __fakelua_cache_sid_" .. tostring(intern(node.name)) .. ");")
                return t
            elseif tag == "index" then
                local obj = gen_single(node.obj)
                local key = gen_single(node.key)
                local t = new_temp("flua_op")
                emit(t .. " = FlGetTable(" .. obj .. ", " .. key .. ");")
                return t
            elseif tag == "func" then
                return make_closure_fragment(node)
            elseif tag == "call" then
                return gen_call(node)
            elseif tag == "table" then
                local t = new_temp("flua_tbl")
                emit("SET_TABLE(" .. t .. ");")
                local posi = 0
                for i = 1, #node.fields do
                    local f = node.fields[i]
                    if f.fieldname ~= nil then
                        local v = gen_single(f.value)
                        emit("FlSetTableStrId(" .. t .. ", __fakelua_cache_sid_" .. tostring(intern(f.fieldname)) .. ", " .. v .. ");")
                    elseif f.key ~= nil then
                        local k = gen_single(f.key)
                        local v = gen_single(f.value)
                        emit("FlSetTable(" .. t .. ", " .. k .. ", " .. v .. ");")
                    else
                        posi = posi + 1
                        local v = gen_single(f.value)
                        emit("FlSetTableInt(" .. t .. ", " .. tostring(posi) .. ", " .. v .. ");")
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
                -- 操作数必须加括号：字面量 (CVar){...} 里的逗号会拆固定参数宏的实参表
                emit(opmap[node.op] .. "((" .. l .. "), (" .. r .. "), " .. t .. ");")
                return t
            elseif tag == "unop" then
                local e = gen_single(node.e)
                local t = new_temp("flua_op")
                if node.op == "not" then
                    emit("OpNot((" .. e .. "), " .. t .. ");")
                elseif node.op == "-" then
                    emit("OpUnaryMinus((" .. e .. "), " .. t .. ");")
                elseif node.op == "#" then
                    emit("OpLen((" .. e .. "), " .. t .. ");")
                elseif node.op == "~" then
                    emit("OpBitNot((" .. e .. "), " .. t .. ");")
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
                    if #stmt.parts == 1 then
                        store_ident(stmt.target_ref, cfrag)
                    else
                        local obj = gen_single(stmt.target_obj)
                        emit("FlSetTableStrId(" .. obj .. ", __fakelua_cache_sid_" .. tostring(intern(stmt.parts[#stmt.parts])) .. ", " .. cfrag .. ");")
                    end
                end
            elseif tag == "assign" then
                local vals = eval_values(stmt.exps, #stmt.targets)
                for i = 1, #stmt.targets do
                    store_target(stmt.targets[i], vals[i])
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
                loop_stack[#loop_stack + 1] = { cont = nil }
                gen_block(stmt.block)
                loop_stack[#loop_stack] = nil
                local cfrag = gen_single(stmt.cond)
                emit("} while (!(FlIsTrue(" .. cfrag .. ")));")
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
                emit("if (" .. ctrl .. ".type_ == VAR_INT && " .. endv .. ".type_ == VAR_INT && " .. stepv .. ".type_ == VAR_INT) {")
                emit("int64_t flua_for_icttrl_" .. uniq .. " = " .. ctrl .. ".data_.i;")
                emit("while (1) {")
                emit("if ((" .. stepv .. ".data_.i > 0 && flua_for_icttrl_" .. uniq .. " > " .. endv .. ".data_.i) || (" .. stepv .. ".data_.i < 0 && flua_for_icttrl_" .. uniq .. " < " .. endv .. ".data_.i)) break;")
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
                emit("}")
                emit("} else {")
                emit("if (" .. ctrl .. ".type_ != VAR_INT && " .. ctrl .. ".type_ != VAR_FLOAT) { FL_RAISE(_S, \"'for' initial value must be a number\"); }")
                emit("if (" .. endv .. ".type_ != VAR_INT && " .. endv .. ".type_ != VAR_FLOAT) { FL_RAISE(_S, \"'for' limit must be a number\"); }")
                emit("double flua_for_fctrl_" .. uniq .. " = CVAR_TO_DOUBLE(" .. ctrl .. ");")
                emit("double flua_for_fend_" .. uniq .. " = CVAR_TO_DOUBLE(" .. endv .. ");")
                emit("double flua_for_fstep_" .. uniq .. " = CVAR_TO_DOUBLE(" .. stepv .. ");")
                emit("while (1) {")
                emit("if ((flua_for_fstep_" .. uniq .. " > 0 && !(flua_for_fctrl_" .. uniq .. " <= flua_for_fend_" .. uniq .. ")) || (flua_for_fstep_" .. uniq .. " < 0 && !(flua_for_fend_" .. uniq .. " <= flua_for_fctrl_" .. uniq .. "))) break;")
                if b.boxed then
                    emit("CVar * " .. b.boxname .. " = FlAllocUpvalueBox(_S, FL_IN_CONST_INIT);")
                    emit("FlStoreUpvalueBox(_S, " .. b.boxname .. ", (CVar){.type_ = VAR_FLOAT, .data_.f = flua_for_fctrl_" .. uniq .. "});")
                else
                    emit("CVar " .. b.cname .. " = (CVar){.type_ = VAR_FLOAT, .data_.f = flua_for_fctrl_" .. uniq .. "};")
                end
                loop_stack[#loop_stack + 1] = { cont = cont_label .. "f" }
                gen_block(stmt.block)
                loop_stack[#loop_stack] = nil
                emit(cont_label .. "f:")
                emit("flua_for_fctrl_" .. uniq .. " += flua_for_fstep_" .. uniq .. ";")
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
                        local srcv = "FlUnboxMulti(" .. res_t .. ", " .. tostring(vi) .. ")"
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
                    if is_expandable(stmt.exps[#stmt.exps]) then
                        error("unsupported in codegen: multi-value return with expanding last expression at " .. tostring(stmt.line) .. ":" .. tostring(stmt.col))
                    end
                    local vals = {}
                    for i = 1, #stmt.exps do
                        vals[#vals + 1] = gen_single(stmt.exps[i])
                    end
                    emit_return("FlMakeMulti(_S, " .. tostring(#vals) .. ", " .. table.concat(vals, ", ") .. ")")
                end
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

        gen_block = function(stmts)
            emit("{")
            for i = 1, #stmts do
                gen_stmt(stmts[i])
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

    local out = {}
    local function puts(s)
        out[#out + 1] = s
    end
    local function puts_all(list)
        for i = 1, #list do
            puts(list[i])
        end
    end

    puts("// Generated by FakeLua selfhost compiler")
    puts("#include <assert.h>")
    puts("#include <math.h>")
    puts("#include <stdarg.h>")
    puts("#include <stdbool.h>")
    puts("#include <stdint.h>")
    puts("#include <stdio.h>")
    puts("#include <stdlib.h>")
    puts("#include <string.h>")
    puts("#include <time.h>")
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
    end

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
            return f.display_name
        end
        if f.lua_qualified ~= nil then
            return f.lua_qualified
        end
        return f.cname
    end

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
        puts("CVar " .. f.cname .. "(" .. table.concat(params, ", ") .. ") {")
        puts_all(spec_entry_lines(display_of(f), f.line or 1))
        for j = 1, #body.temps do
            puts(body.temps[j])
        end
        puts_all(body.lines)
        puts("#if FL_SPEC_TRACK_FRAME")
        puts("{ CVar __fl_frame_ret = kNil; FL_LUA_POP(&__fl_saved_frame); return __fl_frame_ret; }")
        puts("#else")
        puts("return kNil;")
        puts("#endif")
        puts_all(spec_exit_lines())
        puts("}")
    end

    -- fn map（!FL_SPEC_TRACK_FRAME 时 FL_LUA_PUSH 未定义，用静态表补栈回溯名字）
    puts("#if !FL_SPEC_TRACK_FRAME")
    puts("static const FlLuaFnMap fl_lua_fn_map[] = {")
    for i = 1, #all_funcs do
        local f = all_funcs[i]
        puts("    { (const void *)" .. f.cname .. ", " .. c_escape(display_of(f)) .. ", " .. tostring(f.line or 1) .. ", 0 },")
    end
    puts("    { (const void *)__fakelua_init, \"(main chunk)\", 1, 0 },")
    puts("};")
    puts("static const int fl_lua_fn_map_n = " .. tostring(#all_funcs + 1) .. ";")
    puts("#endif")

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
    return out
end
-- ── 编译入口 ──

local function compile_parts(source, runtime_header, source_name)
    if source_name == nil then
        source_name = "<selfhost>"
    end
    local chunk = parse(tokenize(source))
    local resolved = resolve(chunk)
    return generate(chunk, resolved, runtime_header, source_name)
end

local function compile_source(source, runtime_header, source_name)
    return table.concat(compile_parts(source, runtime_header, source_name), "\n")
end

function compile_main(source, runtime_header, source_name)
    return compile_source(source, runtime_header, source_name)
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
std::vector<std::string> g_aot_args;

// 位置参数同时写成 SELFHOST_ARGV_1.. 环境变量：Lua 侧种子语义分析不允许裸读
// flua.args 这类变量，os.getenv 是子集内可用的取参通道（编译器入口用）。
void ExportArgvEnv() {
#ifndef _WIN32
    for (size_t i = 0; i < g_aot_args.size(); ++i) {
        const std::string name = "SELFHOST_ARGV_" + std::to_string(i + 1);
        ::setenv(name.c_str(), g_aot_args[i].c_str(), 1);
    }
#endif
}

int ReadAotEntryCode(State *s, const char *name) {
    int code = 0;
    Call(s, JIT_GCC, name, code);
    return code;
}
}// namespace

int main(int argc, char **argv) {
    for (int i = 1; i < argc; ++i) g_aot_args.emplace_back(argv[i]);
    ExportArgvEnv();
    StateConfig cfg;
    cfg.log_level = LogLevel::Warn;
    const FakeluaStateGuard guard{cfg};
    State *s = guard.GetState();
    try {
        RegisterNativeFunction(s, "flua.set_exit", 0, true, [](State *state, CVar *args, int n) -> CVar {
            g_aot_exit_code.store(static_cast<int>(GetNativeIntArg(state, args, n, 0, 0)));
            g_aot_exit_requested.store(true);
            return NativeNil(state);
        });
        RegisterNativeFunction(s, "flua.args", 0, false, [](State *state, CVar *, int) -> CVar {
            CVar tbl = table::TableHelper::CreateTable(state);
            for (size_t i = 0; i < g_aot_args.size(); ++i) {
                table::TableHelper::SetTableInt(state, tbl, static_cast<int64_t>(i + 1), inter::NativeToFakeluaString(state, g_aot_args[i]));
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

function init()
    local inp = os.getenv("SELFHOST_IN")
    local outp = os.getenv("SELFHOST_OUT")
    local hdrp = os.getenv("SELFHOST_RUNTIME_HDR")
    local gluep = os.getenv("SELFHOST_GLUE_OUT")
    -- 位置参数入口（打包后的 compiler_v1）：AOT 胶水把 argv 写成
    -- SELFHOST_ARGV_1..4 环境变量（种子语义分析不允许裸读 flua.args 变量，
    -- 只能走 getenv）。compiler <in.lua> <out.c> [glue-out] [runtime-hdr]。
    -- 显式环境变量优先，测试链路不变；种子 flua 直跑时只有环境变量入口。
    if inp == nil then
        inp = os.getenv("SELFHOST_ARGV_1")
    end
    if outp == nil then
        outp = os.getenv("SELFHOST_ARGV_2")
    end
    if gluep == nil then
        gluep = os.getenv("SELFHOST_ARGV_3")
    end
    if hdrp == nil then
        hdrp = os.getenv("SELFHOST_ARGV_4")
    end
    if hdrp == nil then
        hdrp = "src/compile/c_runtime_cov.h"
    end
    if inp == nil or outp == nil then
        print("selfhost compiler: SELFHOST_IN/SELFHOST_OUT (or argv) are required")
        return 1
    end
    local source = read_all(inp)
    if source == nil then
        print("selfhost compiler: cannot read " .. inp)
        return 1
    end
    local hdr = read_all(hdrp)
    if hdr == nil then
        print("selfhost compiler: cannot read runtime header " .. hdrp)
        return 1
    end
    local ok, result = pcall(compile_parts, source, hdr, inp)
    if not ok then
        print("compile error: " .. tostring(result))
        return 1
    end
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
    if gluep ~= nil then
        if not write_all(gluep, kGlueMain) then
            print("selfhost compiler: cannot write glue " .. gluep)
            return 1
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

