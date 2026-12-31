local tcc_closures = {
    thrower = function()
        error("boom from tcc")
    end,
    adder = function(x)
        return x + 1
    end,
}

function get_tcc_thrower()
    return tcc_closures.thrower
end

function get_tcc_adder()
    return tcc_closures.adder
end

function verify_tcc_same_and_reject_foreign(foreign_adder, foreign_thrower)
    if tcc_closures.adder(41) ~= 42 then return -1 end
    local sum = 0
    for _, v in ipairs({ 10, 20, 12 }) do sum = sum + v end
    if sum ~= 42 then return -2 end
    local f = load("return 20 + 22")
    if not f or f() ~= 42 then return -3 end

    local ok1, err1 = pcall(function() return foreign_adder(1) end)
    if ok1 or type(err1) ~= "string" or not string.find(err1, "cross-backend closure call is not allowed", 1, true) then return -4 end
    local ok2, err2 = pcall(foreign_adder, 1)
    if ok2 or type(err2) ~= "string" or not string.find(err2, "cross-backend closure call is not allowed", 1, true) then return -5 end
    local ok3, err3 = pcall(foreign_thrower)
    if ok3 or type(err3) ~= "string" or not string.find(err3, "cross-backend closure call is not allowed", 1, true) then return -6 end
    return 1
end
