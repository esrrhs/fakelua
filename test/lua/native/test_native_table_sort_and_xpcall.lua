
            function test_sort_and_xpcall()
                local t = { 5, 1, 4, 2, 3 }
                table.sort(t, function(a, b) return a > b end)
                assert(t[1] == 5 and t[2] == 4 and t[3] == 3 and t[4] == 2 and t[5] == 1)

                local sort_ok, sort_err = pcall(function()
                    table.sort({ 3, 1, 2 }, function(a, b)
                        error("cmp_boom")
                    end)
                end)
                assert(not sort_ok and string.find(sort_err, "cmp_boom", 1, true) ~= nil)

                local xok, xmsg = xpcall(function()
                    error("xp_boom")
                end, function(err)
                    return "handled:" .. err
                end)
                assert(not xok and string.find(xmsg, "handled:", 1, true) == 1 and string.find(xmsg, "xp_boom", 1, true) ~= nil)
                return 1
            end
        