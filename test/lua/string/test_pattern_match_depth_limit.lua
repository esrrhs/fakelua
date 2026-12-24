
        package "main"
        function test_pattern_match_depth_limit()
            local subject = string.rep("a", 1000)
            local pattern = string.rep("a?", 1000)
            local ok, err = pcall(function() return string.find(subject, pattern) end)
            if ok then return -1 end
            if not string.find(tostring(err), "stack overflow", 1, true) then return -2 end
            if string.find("abc", "a?b?c?") ~= 1 then return -3 end
            return 1
        end
    