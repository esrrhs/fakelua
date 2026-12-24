
        package "main"
        function test_weighted_validation()
            local rng = random.new(123)
            if not pcall(function() return rng:weighted({1, 2}) end) then return -1 end
            if pcall(function() return rng:weighted({1, 0/0}) end) then return -2 end
            if pcall(function() return rng:weighted({math.huge, 1}) end) then return -3 end
            if pcall(function() return rng:weighted({0, 0, -1}) end) then return -4 end
            if pcall(function() return rng:weighted({1e308, 1e308, 1e308}) end) then return -5 end
            if rng:weighted({0, 5, 0}) ~= 2 then return -6 end
            return 1
        end
    