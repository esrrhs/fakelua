function call_llvm_from_gcc(adder, thrower)
    local direct = adder(32)
    if direct ~= 42 then return -1 end
    local ok, err = pcall(thrower)
    if ok then return -2 end
    if type(err) ~= "string" or not string.find(err, "boom from llvm", 1, true) then return -3 end
    return 1
end
