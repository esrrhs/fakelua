
        package "main"
        function test_sort_reflexive_comparator()
            local t = {3, 1, 2}
            local ok_always = pcall(function() table.sort(t, function(a, b) return true end) end)
            if ok_always then return -1 end
            local loaded_true = load("return true")
            local ok_loaded = pcall(function() table.sort({2, 1}, loaded_true) end)
            if ok_loaded then return -2 end
            local ok_cycle = pcall(function()
                table.sort({1, 2, 3, 4}, function(a, b) return (a + b) % 2 == 1 or a < b end)
            end)
            local sorted = {5, 3, 4, 1, 2}
            table.sort(sorted, loaded_true == nil and nil or function(a, b) return a < b end)
            if sorted[1] ~= 1 or sorted[5] ~= 5 then return -3 end
            return 1
        end
    