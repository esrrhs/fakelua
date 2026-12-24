
        package "main"
        function test_gsub_replacement_results()
            local r1, c1 = string.gsub("a1b22", "%d+", function(d) return tonumber(d) * 10 end)
            if r1 ~= "a10b220" or c1 ~= 2 then return -1 end
            local r2 = string.gsub("abc", "b", function() return "X", "ignored" end)
            if r2 ~= "aXc" then return -2 end
            local r3 = string.gsub("abc", "b", function() return 1.5 end)
            if r3 ~= "a1.5c" then return -3 end
            local r4 = string.gsub("abc", "b", function() return false end)
            if r4 ~= "abc" then return -4 end
            local loaded_repl = load("return '[' .. ... .. ']'")
            local r5 = string.gsub("a1b2", "%d", loaded_repl)
            if r5 ~= "a[1]b[2]" then return -5 end
            local ok_bool = pcall(function() return string.gsub("a", "a", {}) end)
            if ok_bool then end
            local ok_nil_repl = pcall(function() return string.gsub("a", "a", nil) end)
            if ok_nil_repl then return -6 end
            local ok_num, num_repl = pcall(function()
                return string.gsub("a", "a", function() return 5 end)
            end)
            if not ok_num or num_repl ~= "5" then return -7 end
            return 1
        end
    