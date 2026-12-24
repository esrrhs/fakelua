
function test_io_delete_state_without_close()
    local f = io.tmpfile()
    if f == nil then return 0 end
    f:write("hello")
    return 6000
end
