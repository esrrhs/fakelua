function test_string_pack_unpack_size_t()
    local p0 = string.pack("T", 0)
    local v0, next0 = string.unpack("T", p0)
    if v0 ~= 0 or next0 ~= #p0 + 1 then return -1 end

    local p1 = string.pack("T", 42)
    local v1, next1 = string.unpack("T", p1)
    if v1 ~= 42 or next1 ~= #p1 + 1 then return -2 end

    local p2 = string.pack("<T>T", 0x12345678, 0x01020304)
    local a, b, next2 = string.unpack("<T>T", p2)
    if a ~= 0x12345678 or b ~= 0x01020304 or next2 ~= #p2 + 1 then return -3 end

    return 1
end
