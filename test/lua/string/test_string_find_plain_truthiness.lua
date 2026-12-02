function test_string_find_plain_truthiness()
    -- Lua 5.4：第 4 参 plain 按真假值判定（非 nil/false 均为真）。
    local a, b = string.find("a.b", ".", 1, 1)
    if a ~= 2 or b ~= 2 then return 1 end

    local c, d = string.find("a.b", ".", 1, 0)
    if c ~= 2 or d ~= 2 then return 2 end

    local e, f = string.find("a.b", ".", 1, "")
    if e ~= 2 or f ~= 2 then return 3 end

    local g, h = string.find("a.b", ".", 1, true)
    if g ~= 2 or h ~= 2 then return 4 end

    -- false / nil / 省略：走模式匹配，'.' 匹配首字节
    local i, j = string.find("a.b", ".", 1, false)
    if i ~= 1 or j ~= 1 then return 5 end

    local k, l = string.find("a.b", ".", 1, nil)
    if k ~= 1 or l ~= 1 then return 6 end

    local m, n = string.find("a.b", ".", 1)
    if m ~= 1 or n ~= 1 then return 7 end

    return 1000
end
