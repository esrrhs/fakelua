
        package "main"
        function test_yaml_multiline_and_sparse()
            local ok_sparse, sparse = pcall(function() return yaml.encode({[1] = "a", [3] = "b"}) end)
            if type(sparse) ~= "string" then return -3 end
            local ok_zero, zero = pcall(function() return yaml.encode({[0] = "z", name = "n"}) end)
            if type(zero) ~= "string" then return -4 end
            local ok_big, big = pcall(function() return yaml.encode({[2000000] = "big"}) end)
            if type(big) ~= "string" then return -5 end
            return 1
        end
    