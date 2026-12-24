
        local g_bias = 50

        function compute(a, b)
            return a * b + g_bias
        end

        function transform_label(name)
            return "s2[" .. name .. "]"
        end

        function make_step_sum(base, n)
            local acc = base
            local function step(v)
                acc = acc + v * 10
                return acc
            end
            for i = 1, n do
                step(i)
            end
            return acc
        end

        function tail_acc(n, acc)
            if n <= 0 then
                return acc
            end
            return tail_acc(n - 1, acc + n * 2)
        end

        function run_suite(x, y)
            local c = compute(x, y)
            local h = host_tag(x)
            local m = make_step_sum(10, y)
            local t = tail_acc(y, 0)
            return host_combine(c, h) + m + t
        end
    