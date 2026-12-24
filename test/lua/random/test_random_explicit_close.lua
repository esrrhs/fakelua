
        package "main"
        function test_random_explicit_close()

            local rng = random.new(7)
            if rng:int(1, 3) < 1 then return -1 end
            rng:close()

            return 1
        end
    