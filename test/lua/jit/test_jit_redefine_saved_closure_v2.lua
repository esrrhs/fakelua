function redefined_target()
    return 202
end

function get_saved_redefined_target()
    return redefined_target
end

local _overwrite_init_v2 = 1

function call_saved_and_new_redefined_target(old_fn)
    local old_val = old_fn()
    local new_val = redefined_target()
    if old_val ~= 101 then return -1 end
    if new_val ~= 202 then return -2 end
    return 1
end
