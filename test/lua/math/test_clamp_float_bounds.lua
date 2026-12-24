
        package "main"
        function test_clamp_float_bounds()
            if math.clamp(1.5, 0.5, 2.5) ~= 1.5 then return -1 end
            if pcall(function() return math.clamp(1.5, 2.5, 0.5) end) then return -2 end
            if pcall(function() return math.clamp(1, 2.5, 2) end) then return -3 end
            if math.clamp(3.5, 0.5, 2.5) ~= 2.5 then return -4 end
            return 1
        end
    