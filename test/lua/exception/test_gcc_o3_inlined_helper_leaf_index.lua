local function leaf_index(v)
    return v.missing
end
function o3_caller()
    return leaf_index(nil) + 1
end
