
        package "main"
        function test_os_empty_and_format_edges()

            if os.rename("", "x") ~= nil then return -1 end
            if os.rename("x", "") ~= nil then return -2 end
            if os.remove("") ~= nil then return -3 end
            local d = os.date("12ab")
            if type(d) ~= "string" then return -4 end
            local e = os.date("")
            if e ~= "" then return -5 end
            local ok_loc, loc = pcall(function() return os.setlocale("no_such_locale_zz") end)
            if ok_loc and loc ~= nil then return -6 end
            local ok_t, tv = pcall(function() return os.time({year = 1900, month = 1, day = 1, hour = -100000000}) end)
            print("TIME", ok_t, tv)
            local r1, kind = os.execute("sh -c 'kill -9 $$'")
            print("EXEC", r1, kind)

            return 1
        end
    