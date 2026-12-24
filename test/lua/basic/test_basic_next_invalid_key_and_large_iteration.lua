
local function must_err(fn, needle)
    local ok, err = pcall(fn)
    if ok then return false end
    return string.find(tostring(err), needle, 1, true) ~= nil
end

function test_next_and_pairs_edges()
    if not must_err(function() return next({a = 1}, "nonexistent") end, "invalid key to 'next'") then return 1 end
    if not must_err(function() return next({}, "x") end, "invalid key to 'next'") then return 2 end
    if not must_err(function() return next({10, 20, 30}, 99) end, "invalid key to 'next'") then return 3 end
    if not must_err(function() return next({[1] = 10, [3] = 30}, 2) end, "invalid key to 'next'") then return 4 end
    if not must_err(function() return next({a = 1}, 0 / 0) end, "invalid key to 'next'") then return 5 end
    if next({}, nil) ~= nil then return 6 end

    -- Large mixed array + hash table: O(1) per step via next and first-class pairs
    local t = {}
    for i = 1, 500 do
        t[i] = i
    end
    for i = 1, 3000 do
        t["k" .. i] = i
    end
    local count_next = 0
    local k = nil
    while true do
        local v
        k, v = next(t, k)
        if k == nil then break end
        if t[k] ~= v then return 7 end
        count_next = count_next + 1
    end
    if count_next ~= 3500 then return 8 end

    local iter, s, init = pairs(t)
    local count_pairs = 0
    local pk = init
    while true do
        local pv
        pk, pv = iter(s, pk)
        if pk == nil then break end
        if t[pk] ~= pv then return 9 end
        count_pairs = count_pairs + 1
    end
    if count_pairs ~= 3500 then return 10 end

    return 0
end
