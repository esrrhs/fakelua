
        package "main"
        function test_toml_decode_nesting()
            local arr = "a = " .. string.rep("[", 70) .. string.rep("]", 70)
            local ok, err = pcall(function() return toml.decode(arr) end)
            if ok or string.find(tostring(err), "nesting too deep", 1, true) == nil then return -1 end
            local tbl = "a = " .. string.rep("{k = ", 70) .. "1" .. string.rep("}", 70)
            ok, err = pcall(function() return toml.decode(tbl) end)
            if ok or string.find(tostring(err), "nesting too deep", 1, true) == nil then return -2 end
            return 1
        end
    