
        function mod_caller_recovered(x)
            local ok, _ = pcall(function()
                return mod_leaf_fail()
            end)
            assert(not ok)
            local y = mod_leaf_ok(x)
            error("caller_boom")
            return y
        end
    