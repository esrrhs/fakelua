function redefined_target()
    return 101
end

local saved_box = { fn = redefined_target }

function get_saved_redefined_target()
    return saved_box.fn
end
