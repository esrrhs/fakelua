function test_string_find_nospecials()
    -- PUC-Rio nospecials（^$*+?.([%-，不含 ')'）走纯串路径。
    local a, b = string.find("abc10)def", "10)")
    if a ~= 4 or b ~= 6 then return 1 end

    local c, d = string.find("abc)", ")")
    if c ~= 4 or d ~= 4 then return 2 end

    -- 起始位置与捕获无关的纯串
    local e, f = string.find("xx10)yy10)", "10)", 5)
    if e ~= 8 or f ~= 10 then return 3 end

    -- 含 SPECIALS 的模式仍走模式匹配（'.' 匹配任意字节）
    local g, h = string.find("a.b", ".")
    if g ~= 1 or h ~= 1 then return 4 end

    -- 未找到
    if string.find("abc", "10)") ~= nil then return 5 end

    return 1000
end
