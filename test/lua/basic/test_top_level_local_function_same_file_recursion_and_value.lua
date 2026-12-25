local function fact(n)
    if n <= 1 then
        return 1
    end
    return n * fact(n - 1)
end

local function is_even(n)
    if n == 0 then
        return true
    end
    return is_odd(n - 1)
end

local function is_odd(n)
    if n == 0 then
        return false
    end
    return is_even(n - 1)
end

local function twice(x)
    return x + x
end

local function apply(fn, x)
    return fn(x)
end

function top_level_local_function_same_file_recursion_and_value()
    local r = fact(5)
    if is_even(4) then
        r = r + 10
    end
    if is_odd(3) then
        r = r + 100
    end
    r = r + apply(twice, 7)
    local f = twice
    r = r + f(3)
    return r
end
