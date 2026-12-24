
        local function add_all(...)
            local sum = 0
            for i = 1, select("#", ...) do
                sum = sum + select(i, ...)
            end
            return sum
        end

        local function make_adder(n)
            return function(x) return x + n end
        end

        function portable_smoke()
            local t = { 10, 20, 30, a = 1, b = 2, c = "xy" }
            local add5 = make_adder(5)
            local s = string.upper(t.c) .. tostring(t.a)
            local m = math.sin(0) + math.pow(2, 3) + math.floor(3.7) + math.sqrt(9)
            local v = add_all(1, 2, 3, 4)
            local clk = os.clock()
            local now = os.time()
            local clk_ok = type(clk) == "number" and 1 or 0
            local time_ok = type(now) == "number" and 1 or 0
            return s, m, v, add5(10), #t, clk_ok, time_ok
        end
    