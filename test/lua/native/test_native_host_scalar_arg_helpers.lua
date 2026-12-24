package "HostHelpers"
function defaults()
    return host_join("p1", 7)
end
function omitted()
    return host_join()
end
function bool_as_int()
    return host_scalar_roundtrip(true, 1)
end
function zero_flag()
    -- Lua 语义下 0 是真值，所以 from_int 为 true，返回 from_bool (9)
    if host_scalar_roundtrip(9, 0) == 9 then return 1 else return 0 end
end
function false_flag()
    -- false 是假值，from_int 为 false，返回 NativeBool(from_bool == 0) -> true
    if host_scalar_roundtrip(0, false) then return 1 else return 0 end
end
