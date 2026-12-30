local _s1 = test_save_closure("tcc_thrower", function()
    error("boom from tcc")
end)

local _s2 = test_save_closure("tcc_adder", function(x)
    return x + 1
end)
