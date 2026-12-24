
local function must_err(fn, needle)
    local ok, err = pcall(fn)
    if ok then return false end
    return string.find(tostring(err), needle, 1, true) ~= nil
end

function test_format_edges()
    -- Missing args must error with "no value"
    if not must_err(function() return string.format("%s") end, "no value") then return 1 end
    if not must_err(function() return string.format("%d") end, "no value") then return 2 end
    if not must_err(function() return string.format("%q") end, "no value") then return 3 end
    if not must_err(function() return string.format("%p") end, "no value") then return 4 end
    if not must_err(function() return string.format("%d %s", 1) end, "no value") then return 5 end

    -- Explicit nil remains valid for %s and %q
    if string.format("%s", nil) ~= "nil" then return 6 end
    if string.format("%q", nil) ~= "nil" then return 7 end

    -- Plain %s allows embedded NUL; modified %s rejects embedded NUL
    local with_nul = "a\0b"
    if string.format("%s", with_nul) ~= with_nul then return 8 end
    if not must_err(function() return string.format("%10s", with_nul) end, "string contains zeros") then return 9 end
    if not must_err(function() return string.format("%-5s", with_nul) end, "string contains zeros") then return 10 end
    if not must_err(function() return string.format("%.2s", with_nul) end, "string contains zeros") then return 11 end
    if string.format("%5s", "hi") ~= "   hi" then return 12 end

    -- %q cannot have modifiers
    if not must_err(function() return string.format("%10q", "abc") end, "specifier '%q' cannot have modifiers") then return 13 end
    if not must_err(function() return string.format("%-q", "abc") end, "specifier '%q' cannot have modifiers") then return 14 end
    if not must_err(function() return string.format("%.2q", "abc") end, "specifier '%q' cannot have modifiers") then return 15 end

    -- Existing contract: string.format("%s", {}) errors
    if not must_err(function() return string.format("%s", {}) end, "string expected") then return 16 end

    return 0
end
