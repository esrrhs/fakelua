function run_gcc_with_tcc_closures()
    local cmp_ok = get_tcc_cmp(false)
    local cmp_throw = get_tcc_cmp(true)
    local err_handler = get_tcc_err_handler()

    local ok1, err1 = pcall(function()
        table.sort({ 2, 1 }, cmp_ok)
    end)
    assert(not ok1 and string.find(err1, "cross-backend closure call is not allowed", 1, true) ~= nil)

    local ok2, err2 = pcall(function()
        table.sort({ 2, 1 }, cmp_throw)
    end)
    assert(not ok2 and string.find(err2, "cross-backend closure call is not allowed", 1, true) ~= nil)

    local xok, xmsg = xpcall(function()
        error("gcc_origin_boom")
    end, err_handler)
    assert(not xok and string.find(xmsg, "tcc_caught:", 1, true) == nil and string.find(xmsg, "gcc_origin_boom", 1, true) ~= nil)
    return 1
end
