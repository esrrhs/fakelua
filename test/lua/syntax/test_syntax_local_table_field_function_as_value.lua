function f()
    local t = {}
    t.concat = function(a, b) return a .. b end
    local g = t.concat
    return g("x", "y")
end
