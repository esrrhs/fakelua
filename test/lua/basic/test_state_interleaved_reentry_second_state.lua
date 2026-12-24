
        function boxed_tail(v)
            local box = v * 10
            local function read_box()
                return box
            end
            return read_box() + bridge_call(v)
        end

        function outer_boxed(x)
            return boxed_tail(x * 3)
        end
    