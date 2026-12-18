-- 纯 Lua 语法解析器（含字符串字面量解码与字节字典序比较）。

package "parser"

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
function decode_string_raw(raw)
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

function parse(tokens)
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
    local package_explicit = false
    if at("IDENTIFIER") and peek().text == "package" then
        package_explicit = true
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
    chunk.package_explicit = package_explicit
    chunk.stmts = stmts
    return chunk
end
-- ── 字符串字典序（字节比较）──
-- 注：fakelua 的 < 不支持字符串比较（会走算术路径报错），字典序用字节比较手写。
-- 代码生成清单排序用（保证两次编译输出逐字节一致）。
function str_less(a, b)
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
