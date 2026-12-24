
        package "main"
        function test_multi_num_read()
            local path = os.tmpname()
            local w = io.open(path, "wb")
            w:write("0123456789")
            w:close()

            local r = io.open(path, "rb")
            local e0, s1, s2, eof_n = r:read(0, 4, 6, 5)
            local eof_z = r:read(0)
            r:close()

            local r2 = io.open(path, "rb")
            local ok_big = pcall(function() return r2:read(1, 70 * 1024 * 1024) end)
            r2:close()

            local r3 = io.open(path, "rb")
            local ok_neg = pcall(function() return r3:read(2, -5) end)
            r3:close()

            os.remove(path)
            assert(e0 == "")
            assert(s1 == "0123")
            assert(s2 == "456789")
            assert(eof_n == nil)
            assert(eof_z == nil)
            assert(ok_big == false)
            assert(ok_neg == false)
            return 1
        end
    