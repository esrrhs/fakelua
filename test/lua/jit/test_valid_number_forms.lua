function test_nums()
    local a = 0x1f
    local b = 1e2
    local c = 08
    local d = 1.5e10
    local e = 0X1P-2
    local f = 2.0
    local g = 1 .. 2
    return a + b + c + #g
end
