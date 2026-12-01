function test_string_gsub_percent1_whole_match()
    -- Lua 5.4：无捕获时替换串 %1 与 %0 相同，返回整个匹配。
    local s, n = string.gsub("abc", "a", "%1")
    if s ~= "abc" or n ~= 1 then return 1 end

    s, n = string.gsub("abc", "a", "%0")
    if s ~= "abc" or n ~= 1 then return 2 end

    s, n = string.gsub("abcabc", "ab", "%1X")
    if s ~= "abXcabXc" or n ~= 2 then return 3 end

    -- 有捕获时 %1 仍是第一个捕获
    s, n = string.gsub("a1b2", "(%a)(%d)", "%1")
    if s ~= "ab" or n ~= 2 then return 4 end

    -- %2 在无捕获时仍报错
    local ok, err = pcall(function()
        return string.gsub("abc", "a", "%2")
    end)
    if ok then return 5 end
    if type(err) ~= "string" or not string.find(err, "invalid capture index %2", 1, true) then return 6 end

    -- 锚定 '^' 剥除后，余下的 '^' 是字面量（string.gsub("^abc", "^^", "X")）
    s, n = string.gsub("^abc", "^^", "X")
    if s ~= "Xabc" or n ~= 1 then return 7 end
    s, n = string.gsub("abc", "^^", "X")
    if s ~= "abc" or n ~= 0 then return 8 end

    return 1000
end
