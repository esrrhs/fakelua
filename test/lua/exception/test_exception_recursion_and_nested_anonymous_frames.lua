
        function rec_plain(tag, n)
            if n <= 0 then
                error(tag)
            end
            return (rec_plain(tag, n - 1))
        end

        function nested_anon()
            local outer = function()
                local inner = function()
                    error("anon_boom")
                end
                return (inner())
            end
            return (outer())
        end
    