-- string.format 修饰符语法校验、浮点参数校验与 %p 字符串拦截
local function must_err(fn, needle)
    local ok, err = pcall(fn)
    if ok then
        return false
    end
    if needle == nil then
        return true
    end
    return string.find(tostring(err), needle, 1, true) ~= nil
end

function test_string_format_validation_and_pointer()
    -- 1. 畸形 printf 修饰符必须报错
    if not must_err(function() return string.format("%1.2.3d", 42) end, "invalid conversion") then return 1 end
    if not must_err(function() return string.format("%1-d", 42) end, "invalid conversion") then return 2 end
    if not must_err(function() return string.format("%..5s", "hi") end, "invalid conversion") then return 3 end
    if not must_err(function() return string.format("%1.2.3d") end, "invalid conversion") then return 4 end
    if not must_err(function() return string.format("%+s", "hi") end, "invalid conversion") then return 5 end
    if not must_err(function() return string.format("%0s", "hi") end, "invalid conversion") then return 6 end
    if not must_err(function() return string.format("%#d", 42) end, "invalid conversion") then return 7 end
    if not must_err(function() return string.format("%+u", 42) end, "invalid conversion") then return 8 end

    -- 2. 合法修饰符组合正常格式化
    if string.format("%08x", 255) ~= "000000ff" then return 9 end
    if string.format("%+10.2f", 3.14) ~= "     +3.14" then return 10 end
    if string.format("%.5s", "abcdefg") ~= "abcde" then return 11 end
    if string.format("%#x", 255) ~= "0xff" then return 12 end
    if string.format("%-10s|", "hi") ~= "hi        |" then return 13 end

    -- 3. 浮点格式符拒绝非数字字符串、闭包、table、bool、nil
    if not must_err(function() return string.format("%f", "abc") end, "number expected") then return 14 end
    if not must_err(function() return string.format("%e", "") end, "number expected") then return 15 end
    if not must_err(function() return string.format("%E", "12abc") end, "number expected") then return 16 end
    if not must_err(function() return string.format("%g", function() end) end, "number expected") then return 17 end
    if not must_err(function() return string.format("%G", true) end, "number expected") then return 18 end
    if not must_err(function() return string.format("%f", nil) end, "number expected") then return 19 end

    -- 合法浮点/整数/数字字符串正常通过
    if string.format("%.2f", "3.14") ~= "3.14" then return 20 end
    if string.format("%.1f", 2) ~= "2.0" then return 21 end
    if string.format("%.1f", "-1.5e1") ~= "-15.0" then return 22 end
    local nan_s = string.format("%f", 0 / 0)
    if type(nan_s) ~= "string" or #nan_s == 0 then return 23 end
    local inf_s = string.format("%f", math.huge)
    if type(inf_s) ~= "string" or #inf_s == 0 then return 24 end

    -- 4. %p 拒绝字符串，保留 number 与 nil
    if not must_err(function() return string.format("%p", "abc") end, "number expected") then return 25 end
    if not must_err(function() return string.format("%p", "") end, "number expected") then return 26 end
    if string.format("%p", 0) ~= "0x0" then return 27 end
    local nil_p = string.format("%p", nil)
    if type(nil_p) ~= "string" or not string.find(nil_p, "0x", 1, true) then return 28 end

    return 100
end
