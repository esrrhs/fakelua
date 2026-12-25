function test_string_compare_lexicographic_unsigned_bytes()
    if string.compare("abc", "abd") ~= -1 then return 1 end
    if string.compare("abd", "abc") ~= 1 then return 2 end
    if string.compare("abc", "abc") ~= 0 then return 3 end
    if string.compare("ab", "abc") ~= -1 then return 4 end
    if string.compare("abc", "ab") ~= 1 then return 5 end
    if string.compare("", "") ~= 0 then return 6 end
    if string.compare("", "a") ~= -1 then return 7 end

    -- 大于 0x7f 的字节按无符号比较，大于 ASCII
    local high = "\255"
    local ascii = "\127"
    if string.compare(high, ascii) ~= 1 then return 8 end
    if string.compare(ascii, high) ~= -1 then return 9 end
    if string.compare("\128", "\127") ~= 1 then return 10 end

    -- 嵌入 \0 按长度和字节比较
    if string.compare("a\0b", "a\0c") ~= -1 then return 11 end
    if string.compare("a\0", "a") ~= 1 then return 12 end
    if string.compare("a\0b", "a\0b") ~= 0 then return 13 end
    if string.compare("a", "a\0") ~= -1 then return 14 end

    if not string.lt("abc", "abd") then return 15 end
    if string.lt("abc", "abc") then return 16 end
    if not string.le("abc", "abc") then return 17 end
    if string.le("abd", "abc") then return 18 end
    if not string.gt("abd", "abc") then return 19 end
    if string.gt("abc", "abc") then return 20 end
    if not string.ge("abc", "abc") then return 21 end
    if string.ge("abc", "abd") then return 22 end
    if not string.lt("ab", "abc") then return 23 end
    if not string.lt(ascii, high) then return 24 end
    if not string.gt("a\0b", "a") then return 25 end

    -- 冒号调用
    if not ("abc"):lt("abd") then return 26 end
    if ("abc"):compare("abc") ~= 0 then return 27 end

    -- 数字按字符串库惯例转成字符串
    if string.compare(12, "12") ~= 0 then return 28 end

    -- 关系运算符仍不接受字符串
    local ok = pcall(function()
        return "a" < "b"
    end)
    if ok then return 29 end

    return 100
end
