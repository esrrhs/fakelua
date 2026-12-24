
function kernel_int()
    local n = 1 + 2 * 3
    local q = 7 // 2
    local s = "3.14"
    if #s ~= 4 then return 0 end
    if 0x10 ~= 16 then return 0 end
    return n + q
end
