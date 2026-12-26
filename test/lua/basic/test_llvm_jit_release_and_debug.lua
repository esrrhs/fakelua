package "LlvmJitModes"

local function fib(n)
    if n <= 1 then
        return n
    end
    return fib(n - 1) + fib(n - 2)
end

local function make_adder(base)
    local acc = base
    return function(delta)
        acc = acc + delta
        return acc
    end
end

function run_all(n)
    local f = fib(n)
    local sum = 0
    for i = 1, 100 do
        sum = sum + i
    end
    local add = make_adder(10)
    local c = add(5) + add(7)
    local t = { a = f, b = sum, c = c }
    return t.a + t.b + t.c
end
