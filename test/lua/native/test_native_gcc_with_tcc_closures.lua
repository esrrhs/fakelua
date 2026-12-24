
        function run_gcc_with_tcc_closures()
            local cmp_ok = get_tcc_cmp(false)
            local cmp_throw = get_tcc_cmp(true)
            local err_handler = get_tcc_err_handler()

            local t = { 2, 5, 1, 4, 3 }
            table.sort(t, cmp_ok)
            assert(t[1] == 5 and t[5] == 1)

            local sok, serr = pcall(function()
                table.sort({ 2, 1 }, cmp_throw)
            end)
            assert(not sok and string.find(serr, "tcc_cmp_boom", 1, true) ~= nil)

            local xok, xmsg = xpcall(function()
                error("gcc_origin_boom")
            end, err_handler)
            assert(not xok and string.find(xmsg, "tcc_caught:", 1, true) == 1 and string.find(xmsg, "gcc_origin_boom", 1, true) ~= nil)
            return 1
        end
    