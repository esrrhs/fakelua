local function g(a, b)
    return a
end
local function h(...)
    return 7
end
function many() return g(1, 2, 3) end
