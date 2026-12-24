local function g(a, b)
    return a
end
local function h(...)
    return 7
end
function vararg_ok() return h(1, 2, 3) end
