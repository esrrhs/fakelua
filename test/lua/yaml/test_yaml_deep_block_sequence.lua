
        package "main"
        function test_yaml_deep_block_and_nodes()
            local dashes = ""
            for i = 0, 140 do dashes = dashes .. string.rep("  ", i) .. "-\n" end
            local ok, err = pcall(function() return yaml.decode(dashes) end)
            if ok or string.find(tostring(err), "nesting too deep", 1, true) == nil then return -1 end
            if yaml.decode("~") ~= nil then return -4 end
            return 1
        end
    