-- 差分测试 harness：读文件 → lexer.tokenize → 规范化字符串。
-- 每行一个 token：kind|text|begin_line,begin_col,end_line,end_col
-- 词法错误时返回 "ERROR:<err>"（err 含 fakelua 运行期位置包装，C++ 侧按关键短语比对）。

package "harness"

function run(path)
    local f = io.open(path, "r")
    if f == nil then
        return "ERROR:open"
    end
    local source = f:read("*a")
    f:close()
    if source == nil then
        source = ""
    end
    local function tok(src)
        return lexer.tokenize(src)
    end
    local ok, result = pcall(tok, source)
    if not ok then
        return "ERROR:" .. tostring(result)
    end
    local toks = result
    local parts = {}
    for i = 1, #toks do
        local t = toks[i]
        parts[#parts + 1] = t.kind .. "|" .. t.text .. "|" .. t.line .. "," .. t.col .. "," .. t.end_line .. "," .. t.end_col
    end
    return table.concat(parts, "\n")
end
