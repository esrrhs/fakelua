
function outer_direct(flag)
    local v = inner_direct(flag)
    return v + 1
end

function outer_tail(flag)
    local v = inner_tail(flag)
    return v + 1
end
