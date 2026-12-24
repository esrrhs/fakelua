
function test_utf8_lax()
    local sur = "\237\160\128" -- U+D800
    local len_strict, pos_strict = utf8.len(sur)
    if len_strict ~= nil or pos_strict ~= 1 then return 1 end
    local len_false, pos_false = utf8.len(sur, 1, -1, false)
    if len_false ~= nil or pos_false ~= 1 then return 2 end
    local len_nil, pos_nil = utf8.len(sur, 1, -1, nil)
    if len_nil ~= nil or pos_nil ~= 1 then return 3 end
    if utf8.len(sur, 1, -1, true) ~= 1 then return 4 end
    if utf8.len(sur, 1, -1, 1) ~= 1 then return 5 end
    if utf8.codepoint(sur, 1, -1, true) ~= 0xD800 then return 6 end
    if pcall(function() return utf8.codepoint(sur, 1, -1, false) end) then return 7 end

    -- Extended 4/5/6-byte UTF-8 up to 0x7FFFFFFF in lax mode
    local ext4 = "\244\144\128\128" -- 0x110000
    local ext5 = "\248\136\128\128\128" -- 0x200000
    local ext6a = "\252\132\128\128\128\128" -- 0x4000000
    local ext6b = "\253\191\191\191\191\191" -- 0x7FFFFFFF
    if utf8.len(ext4) ~= nil or utf8.len(ext4, 1, -1, true) ~= 1 then return 8 end
    if utf8.codepoint(ext4, 1, -1, true) ~= 0x110000 then return 9 end
    if utf8.len(ext5) ~= nil or utf8.len(ext5, 1, -1, true) ~= 1 then return 10 end
    if utf8.codepoint(ext5, 1, -1, true) ~= 0x200000 then return 11 end
    if utf8.len(ext6a) ~= nil or utf8.len(ext6a, 1, -1, true) ~= 1 then return 12 end
    if utf8.codepoint(ext6a, 1, -1, true) ~= 0x4000000 then return 13 end
    if utf8.len(ext6b) ~= nil or utf8.len(ext6b, 1, -1, true) ~= 1 then return 14 end
    if utf8.codepoint(ext6b, 1, -1, true) ~= 0x7FFFFFFF then return 15 end

    -- Overlong encodings and 0xFE/0xFF stay invalid even in lax mode
    local overlongs = {
        "\192\128",
        "\224\128\128",
        "\240\128\128\128",
        "\248\128\128\128\128",
        "\252\128\128\128\128\128",
        "\254\128\128\128\128\128",
        "\255",
    }
    for i = 1, #overlongs do
        local l, p = utf8.len(overlongs[i], 1, -1, true)
        if l ~= nil or p ~= 1 then return 20 + i end
        if pcall(function() return utf8.codepoint(overlongs[i], 1, -1, true) end) then return 30 + i end
    end

    -- utf8.codes with lax=true vs strict
    local mixed = "A" .. sur .. ext6b
    local positions = {}
    local cps = {}
    for p, c in utf8.codes(mixed, true) do
        positions[#positions + 1] = p
        cps[#cps + 1] = c
    end
    if #positions ~= 3 then return 40 end
    if positions[1] ~= 1 or cps[1] ~= 0x41 then return 41 end
    if positions[2] ~= 2 or cps[2] ~= 0xD800 then return 42 end
    if positions[3] ~= 5 or cps[3] ~= 0x7FFFFFFF then return 43 end
    if pcall(function()
        for p, c in utf8.codes(mixed) do end
    end) then return 44 end

    return 0
end
