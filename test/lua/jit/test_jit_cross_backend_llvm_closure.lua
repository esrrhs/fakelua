local llvm_closures = {
    thrower = function()
        error("boom from llvm")
    end,
    adder = function(x)
        return x + 10
    end,
}

function get_llvm_thrower()
    return llvm_closures.thrower
end

function get_llvm_adder()
    return llvm_closures.adder
end

function verify_llvm_same_and_reject_foreign(foreign_adder, foreign_thrower)
    if llvm_closures.adder(32) ~= 42 then return -1 end
    local sum = 0
    for _, v in ipairs({ 1, 2, 3, 4 }) do sum = sum + v end
    if sum ~= 10 then return -2 end
    local f = load("return 100 - 58")
    if not f or f() ~= 42 then return -3 end

    local ok1, err1 = pcall(function() return foreign_adder(41) end)
    if ok1 or type(err1) ~= "string" or not string.find(err1, "cross-backend closure call is not allowed", 1, true) then return -4 end
    local ok2, err2 = pcall(foreign_adder, 41)
    if ok2 or type(err2) ~= "string" or not string.find(err2, "cross-backend closure call is not allowed", 1, true) then return -5 end
    local ok3, err3 = pcall(foreign_thrower)
    if ok3 or type(err3) ~= "string" or not string.find(err3, "cross-backend closure call is not allowed", 1, true) then return -6 end
    return 1
end
