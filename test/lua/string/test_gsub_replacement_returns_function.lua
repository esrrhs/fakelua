
        package "main"
        function test_gsub_returns_function()
            local ok, err = pcall(function() return string.gsub("abc", "b", function() return function() end end) end)
            if ok then return -1 end
            if not string.find(tostring(err), "invalid replacement value (a function)", 1, true) then return -2 end
            return 1
        end
    