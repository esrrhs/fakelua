
function inner_direct(flag)
    local r = boom_on_flag(flag, 1, 2)
    return r + 1
end

function inner_tail(flag)
    return boom_on_flag(flag, 1, 2)
end
