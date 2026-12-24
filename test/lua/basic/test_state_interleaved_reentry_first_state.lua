
        function boxed_tail(v)
            local box = v * 2
            local function read_box()
                return box
            end
            local sub = bridge_call(v)
            return read_box() + sub
        end

        function outer_boxed(x)
            return boxed_tail(x + 1)
        end
    