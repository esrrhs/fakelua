
local function must_err(fn, needle)
    local ok, err = pcall(fn)
    if ok then return false end
    return string.find(tostring(err), needle, 1, true) ~= nil
end

function test_tonumber_lua54_base()
    if not must_err(function() return tonumber(10, 16) end, "string expected, got number") then return 1 end
    if not must_err(function() return tonumber(3.14, 10) end, "string expected, got number") then return 2 end
    if not must_err(function() return tonumber(true, 16) end, "string expected, got boolean") then return 3 end
    if not must_err(function() return tonumber(nil, 16) end, "string expected, got nil") then return 4 end
    if not must_err(function() return tonumber({}, 16) end, "string expected, got table") then return 5 end
    if tonumber(10, nil) ~= 10 then return 6 end
    if tonumber("0x10", 16) ~= nil then return 7 end
    if tonumber("0X10", 16) ~= nil then return 8 end
    if tonumber("-0x10", 16) ~= nil then return 9 end
    if tonumber("10.5", 10) ~= nil then return 10 end
    if tonumber("ff", 16) ~= 255 then return 11 end
    if tonumber("  -ff  ", 16) ~= -255 then return 12 end
    if tonumber("0x10") ~= 16 then return 13 end
    if tonumber("123", 0) ~= nil then return 14 end
    return 0
end
