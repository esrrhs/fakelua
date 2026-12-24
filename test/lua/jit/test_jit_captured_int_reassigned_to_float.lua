
        function chart_like(w)
            local function read_w()
                return w
            end
            if w <= 0 then
                w = dyn_width()
            end
            local iw = w - 54
            return iw + read_w()
        end

        function captured_local_reassigned_float()
            local a = 10
            local function bump()
                a = a + 0.5
            end
            bump()
            local b = a - 2
            return b
        end
    