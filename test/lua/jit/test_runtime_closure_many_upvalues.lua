package "main"
function many_upvalues()
    local v1 = 1
    local v2 = 2
    local v3 = 3
    local v4 = 4
    local v5 = 5
    local v6 = 6
    local v7 = 7
    local v8 = 8
    local v9 = 9
    local v10 = 10
    local v11 = 11
    local v12 = 12
    local v13 = 13
    local v14 = 14
    local v15 = 15
    local v16 = 16
    local v17 = 17
    local v18 = 18
    local v19 = 19
    local v20 = 20
    local function inner() return v1 + v2 + v3 + v4 + v5 + v6 + v7 + v8 + v9 + v10 + v11 + v12 + v13 + v14 + v15 + v16 + v17 + v18 + v19 + v20 end
    return inner()
end
