function test_string_gmatch_init()
    -- Lua 5.4：string.gmatch(s, pattern [, init]) 支持可选起始位置。
    local r = {}
    for w in string.gmatch("abcde", ".", 3) do
        r[#r + 1] = w
    end
    if #r ~= 3 or r[1] ~= "c" or r[2] ~= "d" or r[3] ~= "e" then return 1 end

    r = {}
    for w in string.gmatch("abc", ".", 1) do
        r[#r + 1] = w
    end
    if #r ~= 3 or r[1] ~= "a" or r[2] ~= "b" or r[3] ~= "c" then return 2 end

    -- init=0 与 1 等价（NormalizePos 后钳到 1）
    r = {}
    for w in string.gmatch("abc", ".", 0) do
        r[#r + 1] = w
    end
    if #r ~= 3 or r[1] ~= "a" then return 3 end

    -- 显式 nil 与省略等价
    r = {}
    for w in string.gmatch("ab", ".", nil) do
        r[#r + 1] = w
    end
    if #r ~= 2 or r[1] ~= "a" or r[2] ~= "b" then return 4 end

    r = {}
    for w in string.gmatch("abc", ".", -1) do
        r[#r + 1] = w
    end
    if #r ~= 1 or r[1] ~= "c" then return 5 end

    r = {}
    for w in string.gmatch("abc", ".", -2) do
        r[#r + 1] = w
    end
    if #r ~= 2 or r[1] ~= "b" or r[2] ~= "c" then return 6 end

    -- 超过 len+1：无匹配
    r = {}
    for w in string.gmatch("abc", ".", 6) do
        r[#r + 1] = w
    end
    if #r ~= 0 then return 7 end

    -- init = len+1：允许尾后空匹配
    r = {}
    for w in string.gmatch("abc", ".*", 4) do
        r[#r + 1] = w
    end
    if #r ~= 1 or r[1] ~= "" then return 8 end

    -- 字符类模式 + init（也覆盖 Search 快扫路径）
    r = {}
    for w in string.gmatch("a12b34c", "%d+", 3) do
        r[#r + 1] = w
    end
    if #r ~= 2 or r[1] ~= "2" or r[2] ~= "34" then return 9 end

    return 1000
end
