
function test_colon_pack()
    local packed = (">I4"):pack(42)
    if packed ~= string.pack(">I4", 42) then return 1 end
    if (">I4"):packsize() ~= 4 then return 2 end
    local v, next_pos = (">I4"):unpack(packed)
    if v ~= 42 or next_pos ~= 5 then return 3 end
    local fmt = "<i2H"
    local p2 = fmt:pack(-3, 7)
    if fmt:packsize() ~= 4 then return 4 end
    local a, b, pos2 = fmt:unpack(p2)
    if a ~= -3 or b ~= 7 or pos2 ~= 5 then return 5 end
    return 0
end
