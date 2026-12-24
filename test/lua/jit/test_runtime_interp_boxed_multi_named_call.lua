
        package "main"
        function interp_pair(a, b)
            return a + b, a * b
        end
        function interp_boxed_multi(x)
            local captured = x
            local function bump()
                captured = captured + 1
                return captured
            end
            bump()
            return captured, interp_pair(captured, 3)
        end
        function interp_named_caller()
            local a, b, c = interp_boxed_multi(4)
            local p1, p2 = interp_pair(a, b)
            return a + b + c + p1 + p2
        end
    