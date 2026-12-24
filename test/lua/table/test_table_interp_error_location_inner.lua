
local const_arr = { 10, 20 }
local const_rec = { x = 1 }

function inner_get_nontable(x)
    return x[1]
end

function inner_set_nontable(x)
    x[1] = 2
    return 0
end

function inner_get_nilkey()
    local t = { 1, 2 }
    local k = nil
    return t[k]
end

function inner_set_nilkey()
    local t = { 1, 2 }
    local k = nil
    t[k] = 3
    return 0
end

function inner_get_nankey()
    local t = { 1, 2 }
    local k = 0.0 / 0.0
    return t[k]
end

function inner_set_nankey()
    local t = { 1, 2 }
    local k = 0.0 / 0.0
    t[k] = 3
    return 0
end

function inner_const_arr_overwrite()
    const_arr[1] = 99
    return 0
end

function inner_const_arr_append()
    const_arr[3] = 30
    return 0
end

function inner_const_rec_update()
    const_rec.x = 2
    return 0
end

function inner_const_rec_insert()
    const_rec.y = 2
    return 0
end
