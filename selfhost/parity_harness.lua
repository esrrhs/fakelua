-- 全语料差分 harness：读目标文件与运行时头 → main.compile_check → "OK" / "ERR:<msg>"。
-- 由 test_selfhost (selfhost_parity) 调用，与种子 CompileFile 在同一全新 State 环境下逐文件比对。

package "parity"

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

function run(path, header_path, version, roots_csv)
    local source = read_all(path)
    if source == nil then
        return "ERR:open"
    end
    local header = read_all(header_path)
    if header == nil then
        return "ERR:header"
    end
    local roots = {}
    if roots_csv ~= nil then
        for name in string.gmatch(roots_csv, "[^,]+") do
            roots[name] = true
        end
    end
    local function check()
        return main.compile_check(source, header, path, nil, version, roots)
    end
    local ok, result = pcall(check)
    if not ok then
        return "ERR:" .. tostring(result)
    end
    return result
end
