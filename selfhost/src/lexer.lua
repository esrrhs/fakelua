-- 纯 Lua 词法分析器（自举 Stage 1）。
--
-- 与 src/compile/flex/scanner.l 逐规则对应：token 种类名与 bison 的 make_* 一致，
-- STRING/NUMBER/IDENTIFIER 的值、token 的起止行列、以及错误信息都按 flex 版本复刻。
-- tokenize(source) 返回数组，每项为
--   { kind=, text=, line=, col=, end_line=, end_col= }
-- 其中 text 只有 NUMBER/IDENTIFIER/STRING 有值（与 bison 语义值对应），其余为 ""。
-- 位置与 flex 一致：行列 1-based，列按字节计，CRLF/CR/LF 均算一个换行；
-- end 是最后一个字节之后的位置（与 yy::location 的 begin/end 语义相同）。
-- 词法错误用 error() 抛出，消息与 scanner.l 的 syntax_error 文案一致。

package "lexer"

function tokenize(source)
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
