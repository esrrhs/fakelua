
package "StrExtra"
local function pair()
    return 11, 22
end
function test_q_and_signed_pack()
    local raw = "a\"b\\c\nd\re\tf\ag\bh\fi\vj\0k\1l"
    local q = string.format("%q", raw)
    if string.sub(q, 1, 1) ~= "\"" then return -1 end
    local fm = string.format("%d-%d", pair())
    if fm ~= "11-22" then return -2 end
    local packed = string.pack("<i3>i5", -12345, -123456789)
    local a, b = string.unpack("<i3>i5", packed)
    if a ~= -12345 or b ~= -123456789 then return -3 end
    return 1
end
