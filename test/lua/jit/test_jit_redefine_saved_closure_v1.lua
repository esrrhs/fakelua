function redefined_target()
    return 101
end

local _saved_v1 = test_save_closure("redef", redefined_target)
