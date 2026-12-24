
        package "main"
        function test_ini_nil_values()

            local ok, out = pcall(function() return ini.encode({s = {a = nil, b = "x"}}) end)
            print("INI", ok, out)
            local ok2, out2 = pcall(function() return ini.encode({a = nil, b = "x"}) end)
            print("INI2", ok2, out2)

            return 1
        end
    