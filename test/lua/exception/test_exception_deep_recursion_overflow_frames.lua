
        function deep_ok(tag, n)
            if n <= 0 then
                return 1
            end
            return 1 + deep_ok(tag, n - 1)
        end

        function deep_fail(tag, n)
            if n <= 0 then
                error(tag)
            end
            return (deep_fail(tag, n - 1))
        end

        function shallow_after_deep()
            local v = deep_ok("ok", 270)
            local ok, _ = pcall(function()
                return deep_fail("caught", 270)
            end)
            assert(v == 271 and not ok)
            error("shallow_boom")
        end
    