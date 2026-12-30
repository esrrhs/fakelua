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

function call_tcc_from_llvm(adder, thrower)
    local ok1, val = pcall(adder, 41)
    if not ok1 or val ~= 42 then return -1 end
    local ok2, err = pcall(thrower)
    if ok2 then return -2 end
    if type(err) ~= "string" or not string.find(err, "boom from tcc", 1, true) then return -3 end
    return 1
end
