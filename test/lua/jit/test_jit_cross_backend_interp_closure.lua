local interp_closures = {
    thrower = function()
        error("boom from interp")
    end,
    adder = function(x)
        return x + 1000
    end,
}

function get_interp_thrower()
    return interp_closures.thrower
end

function get_interp_adder()
    return interp_closures.adder
end

local function tail_invoke(fn, x)
    return fn(x)
end

function verify_interp_same_and_reject_foreign(foreign_adder, foreign_thrower)
    if interp_closures.adder(23) ~= 1023 then return -1 end
    local sum = 0
    for _, v in ipairs({ 7, 8, 9 }) do sum = sum + v end
    if sum ~= 24 then return -2 end
    local f = load("return 21 * 2")
    if not f or f() ~= 42 then return -3 end

    local ok1, err1 = pcall(function() return foreign_adder(1) end)
    if ok1 or type(err1) ~= "string" or not string.find(err1, "cross-backend closure call is not allowed", 1, true) then return -4 end
    local ok2, err2 = pcall(foreign_adder, 1)
    if ok2 or type(err2) ~= "string" or not string.find(err2, "cross-backend closure call is not allowed", 1, true) then return -5 end
    local ok3, err3 = pcall(foreign_thrower)
    if ok3 or type(err3) ~= "string" or not string.find(err3, "cross-backend closure call is not allowed", 1, true) then return -6 end
    local ok4, err4 = pcall(function() return tail_invoke(foreign_adder, 1) end)
    if ok4 or type(err4) ~= "string" or not string.find(err4, "cross-backend closure call is not allowed", 1, true) then return -7 end
    return 1
end
