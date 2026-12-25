local function rejected(fn)
    local ok = pcall(fn)
    return not ok
end

function test_string_compare_rejects_non_string_arguments()
    if not rejected(function() return string.compare(true, "a") end) then return 1 end
    if not rejected(function() return string.compare("a", false) end) then return 2 end
    if not rejected(function() return string.compare(nil, "a") end) then return 3 end
    if not rejected(function() return string.compare("a", {}) end) then return 4 end
    if not rejected(function() return string.lt(true, "a") end) then return 5 end
    if not rejected(function() return string.le("a", {}) end) then return 6 end
    if not rejected(function() return string.gt(nil, "a") end) then return 7 end
    if not rejected(function() return string.ge("a", true) end) then return 8 end
    if not rejected(function() return string.compare("a") end) then return 9 end
    if not rejected(function() return string.lt() end) then return 10 end
    return 100
end
