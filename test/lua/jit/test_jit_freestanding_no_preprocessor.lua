-- Standalone script exercising arithmetic, tables, closures, strings, varargs, and pcall
-- to verify freestanding C code generation with emit_line_directives = false has zero '#' lines.

local function make_adder(base)
    return function(x)
        return base + x
    end
end

local function sum_varargs(...)
    local total = 0
    local args = { ... }
    for i = 1, #args do
        total = total + args[i]
    end
    return total
end

function test()
    local add10 = make_adder(10)
    local t = { a = add10(5), b = sum_varargs(1, 2, 3, 4) }
    local s = string.upper("ok") .. ":" .. tostring(t.a + t.b)
    local ok, err = pcall(function()
        error("expected-boom")
    end)
    if ok then
        return "unexpected-ok"
    end
    if string.find(tostring(err), "expected-boom", 1, true) == nil then
        return "wrong-err"
    end
    return s
end
