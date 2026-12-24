
function f(x)
    local t = {}
    table.insert(t, math.floor(x))
    local p = math.pi
    local c = string.charpattern
    local s = tostring(math.maxinteger)
    if t[1] == 3 and p > 3.0 and #c == 1 and #s > 0 then
        return s
    end
    return "bad"
end
