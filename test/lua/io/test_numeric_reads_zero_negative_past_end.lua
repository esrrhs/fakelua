
        package "main"
        function test_io_numeric_reads()
            local path = os.tmpname()
            local f = io.open(path, "w")
            f:write("abcdef")
            f:close()
            f = io.open(path, "r")
            local a = f:read(2)
            print("IO a", a)
            local z = f:read(0)
            print("IO z", z)
            local neg = pcall(function() return f:read(-1) end)
            print("IO neg", neg)
            local fl = f:read(2.0)
            print("IO fl", fl)
            local rest = f:read(100)
            print("IO rest", rest)
            local eof = f:read(3)
            print("IO eof", eof)
            local z2 = f:read(0)
            print("IO z2", z2)
            f:close()
            os.remove(path)
            return 1
        end
    