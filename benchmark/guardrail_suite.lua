package "main"

-- FakeLua CI Benchmark Guardrail Suite
--
-- Runs identically on flua (all backends: interp, tcc, gcc, llvm) and native
-- Lua 5.4 (via tools/benchmark_guardrail.py which strips the package line and
-- drives init -> update* -> fini).
--
-- Each update() call runs a single benchmark iteration so flua's per-frame
-- arena resets cleanly between iterations (no cross-iteration memory buildup).
--
-- Environment variables:
--   BENCH_CASE    : single case name or "all" (default: "all")
--   BENCH_WARMUP  : warmup iterations per case (default: 1)
--   BENCH_ITERS   : measured iterations per case (default: 5)

local function fib(n)
    if n <= 1 then
        return n
    end
    return fib(n - 1) + fib(n - 2)
end

local function bench_fib()
    local r = 0
    for i = 1, 8 do
        r = fib(28)
    end
    return r
end

-- Non-foldable integer LCG + modulo accumulation loop.
-- Unlike sum(1..n), this cannot be reduced to a closed-form formula by -O3.
local function bench_int_loop()
    local x = 1234567
    local acc = 0
    for i = 1, 4000000 do
        x = (x * 1664525 + 1013904223) % 4294967296
        acc = (acc + (x % 97)) % 1000000007
    end
    return acc
end

-- IEEE-754 floating-point Horner polynomial evaluation.
local function bench_float_poly()
    local sum = 0.0
    for i = 1, 2000000 do
        local x = i * 0.0000005
        local y = 1.0
        y = y * x + 2.0
        y = y * x + 3.0
        y = y * x + 4.0
        y = y * x + 5.0
        y = y * x + 6.0
        y = y * x + 7.0
        sum = sum + y
    end
    return math.floor(sum)
end

local function bench_sieve()
    local n = 50000
    local total = 0
    for rep = 1, 16 do
        local is_prime = {}
        for i = 2, n do
            is_prime[i] = true
        end
        local i = 2
        while i * i <= n do
            if is_prime[i] then
                local j = i * i
                while j <= n do
                    is_prime[j] = false
                    j = j + i
                end
            end
            i = i + 1
        end
        local count = 0
        for k = 2, n do
            if is_prime[k] then
                count = count + 1
            end
        end
        total = total + count
    end
    return total
end

local function bench_bubble_sort()
    local n = 300
    local acc = 0
    for rep = 1, 40 do
        local t = {}
        for i = 1, n do
            t[i] = n - i + 1
        end
        for i = 1, n do
            for j = 1, n - i do
                if t[j] > t[j + 1] then
                    local tmp = t[j]
                    t[j] = t[j + 1]
                    t[j + 1] = tmp
                end
            end
        end
        acc = acc + t[1] + t[n]
    end
    return acc
end

local function bench_matmul()
    local n = 70
    local a = {}
    local b = {}
    local c = {}
    for i = 1, n * n do
        a[i] = i % 10
        b[i] = (i * 3) % 10
        c[i] = 0
    end
    for rep = 1, 8 do
        for i = 0, n - 1 do
            local row = i * n
            for j = 0, n - 1 do
                local sum = 0
                for k = 0, n - 1 do
                    sum = sum + a[row + k + 1] * b[k * n + j + 1]
                end
                c[row + j + 1] = sum
            end
        end
    end
    local diag = 0
    for i = 0, n - 1 do
        diag = diag + c[i * n + i + 1]
    end
    return diag
end

local function make_counter(start)
    local c = start
    return function()
        c = c + 1
        return c
    end
end

local function bench_closure()
    local s = 0
    for i = 1, 400000 do
        local c1 = make_counter(i)
        s = s + c1() + c1()
    end
    return s
end

local function bench_hash_map()
    local total = 0
    for rep = 1, 16 do
        local t = {}
        for i = 1, 5000 do
            t["k_" .. tostring(i)] = i
        end
        local s = 0
        for i = 1, 5000 do
            s = s + (t["k_" .. tostring(i)] or 0)
        end
        total = total + s
    end
    return total
end

local function bench_string_ops()
    local acc = 0
    for i = 1, 60000 do
        local s = string.format("item_%06d_val_%d", i, i % 97)
        local sub = string.sub(s, 6, 11)
        local p = string.find(s, "val_", 1, true)
        local joined = sub .. ":" .. tostring(p)
        acc = acc + #joined
    end
    return acc
end

local NUM_CASES = 9

local function case_name(idx)
    if idx == 1 then return "fib"
    elseif idx == 2 then return "int_loop"
    elseif idx == 3 then return "float_poly"
    elseif idx == 4 then return "sieve"
    elseif idx == 5 then return "bubble_sort"
    elseif idx == 6 then return "matmul"
    elseif idx == 7 then return "closure"
    elseif idx == 8 then return "hash_map"
    elseif idx == 9 then return "string_ops"
    end
    return ""
end

local function run_case(idx)
    if idx == 1 then return bench_fib()
    elseif idx == 2 then return bench_int_loop()
    elseif idx == 3 then return bench_float_poly()
    elseif idx == 4 then return bench_sieve()
    elseif idx == 5 then return bench_bubble_sort()
    elseif idx == 6 then return bench_matmul()
    elseif idx == 7 then return bench_closure()
    elseif idx == 8 then return bench_hash_map()
    elseif idx == 9 then return bench_string_ops()
    end
    error("unknown benchmark index: " .. tostring(idx))
end

local function expected_result(idx)
    if idx == 1 then return 317811
    elseif idx == 2 then return 192013539
    elseif idx == 3 then return 27485724
    elseif idx == 4 then return 82128
    elseif idx == 5 then return 12040
    elseif idx == 6 then return 99225
    elseif idx == 7 then return 160001600000
    elseif idx == 8 then return 200040000
    elseif idx == 9 then return 540000
    end
    return 0
end

local function parse_int_env(name, fallback)
    local v = os.getenv(name)
    if v == nil or v == "" then
        return fallback
    end
    local n = tonumber(v)
    if n == nil then
        return fallback
    end
    return math.floor(n)
end

function init()
    local target_case = os.getenv("BENCH_CASE")
    if target_case == nil or target_case == "" then
        target_case = "all"
    end
    local warmup_iters = parse_int_env("BENCH_WARMUP", 1)
    local measure_iters = parse_int_env("BENCH_ITERS", 5)

    local matched = 0
    for idx = 1, NUM_CASES do
        local name = case_name(idx)
        if target_case == "all" or target_case == name then
            matched = matched + 1
            local exp = expected_result(idx)
            for step = 1, warmup_iters + measure_iters do
                local t0 = os.clock()
                local res = run_case(idx)
                local elapsed_ms = (os.clock() - t0) * 1000.0
                if exp ~= 0 and res ~= exp then
                    error(string.format("benchmark %s result mismatch: got %s, expected %s",
                        name, tostring(res), tostring(exp)))
                end
                if step > warmup_iters then
                    local iter_num = step - warmup_iters
                    print(string.format("BENCH_SAMPLE %s %d %.4f %s", name, iter_num, elapsed_ms, tostring(res)))
                end
            end
        end
    end
    if matched == 0 then
        error("unknown BENCH_CASE: " .. tostring(target_case))
    end
    return 0
end

function fini()
    return 0
end
