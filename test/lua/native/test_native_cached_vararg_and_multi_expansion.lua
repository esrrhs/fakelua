
            local function two_vals()
                return 3, 4
            end

            local function tail_vararg(a, b, c)
                return vararg_sum(a, b, c)
            end

            local function boxed_multi_and_combine(...)
                local captured = 5
                local bump = function()
                    captured = captured + 1
                    return captured
                end
                local function emit_pair()
                    return bump(), 20
                end
                local function emit_combined(...)
                    return captured, ...
                end
                local p1, p2 = emit_pair()
                local c1, c2, c3 = emit_combined(10, ...)
                return p1 + p2 + c1 + c2 + c3
            end

            local function sum_select(...)
                local n = select("#", ...)
                local acc = 0
                for i = 1, n do
                    acc = acc + select(i, ...)
                end
                return acc
            end

            function run_native_fast_path()
                local acc = 0
                for i = 1, 5 do
                    acc = acc + vararg_sum() + vararg_sum(i) + tail_vararg(1, 2, i)
                end
                local from_multi = vararg_sum(10, two_vals())
                local non_last = fixed_pair(two_vals(), 7)
                local from_pair_multi = fixed_pair(two_vals())
                local sel = sum_select(2, 4, 6, 8)
                local boxed = boxed_multi_and_combine(30)
                return acc * 10000 + from_multi * 100 + non_last + from_pair_multi + sel + boxed
            end

            function call_fixed_bad_arity()
                local ok = fixed_pair(1, 2)
                return ok + fixed_pair(1, 2, 3)
            end
        