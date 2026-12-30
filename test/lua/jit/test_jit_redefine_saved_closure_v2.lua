function redefined_target()
    return 202
end

local _overwrite_init_v2 = 1

function call_saved_and_new_redefined_target()
    local old_fn = test_load_closure("redef")
    local old_val = old_fn()
    local new_val = redefined_target()
    if old_val ~= 101 then return -1 end
    if new_val ~= 202 then return -2 end
    return 1
end
