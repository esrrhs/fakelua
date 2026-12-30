local _s1 = test_save_closure("llvm_thrower", function()
    error("boom from llvm")
end)

local _s2 = test_save_closure("llvm_adder", function(x)
    return x + 10
end)

function call_tcc_from_llvm()
    local adder = test_load_closure("tcc_adder")
    local thrower = test_load_closure("tcc_thrower")
    local ok1, val = pcall(adder, 41)
    if not ok1 or val ~= 42 then return -1 end
    local ok2, err = pcall(thrower)
    if ok2 then return -2 end
    if type(err) ~= "string" or not string.find(err, "boom from tcc", 1, true) then return -3 end
    return 1
end
