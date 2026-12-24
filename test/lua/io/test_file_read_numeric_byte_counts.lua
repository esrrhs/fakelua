
package "IoReadNum"
function test_numeric_reads()
    local path = os.tmpname()
    local wf = io.open(path, "wb")
    wf:write("abcdef")
    wf:close()

    local rf = io.open(path, "rb")
    local z1 = rf:read(0)
    local p1 = rf:read(3)
    local p2 = rf:read(10)
    local eof_z = rf:read(0)
    local eof_n = rf:read(4)
    local ok_neg = pcall(function() return rf:read(-1) end)
    local ok_big = pcall(function() return rf:read(100000000) end)
    rf:close()
    os.remove(path)

    if z1 ~= "" then return -1 end
    if p1 ~= "abc" then return -2 end
    if not ok_neg and ok_big then return -3 end
    if p2 ~= "def" then return -4 end
    if eof_z ~= nil then return -5 end
    if eof_n ~= nil then return -6 end
    if ok_big then return -7 end
    return 1
end
