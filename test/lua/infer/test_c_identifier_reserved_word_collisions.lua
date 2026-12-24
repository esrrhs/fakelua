
package "main"
function reserved_locals()
    local int = 1
    local flua_id_int = 2
    local int2 = 3
    return int + flua_id_int + int2
end
local double = 4
local flua_id_double = 5
function reserved_file_level()
    return double + flua_id_double
end
