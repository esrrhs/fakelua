local function helper()
    return 22
end

function top_level_local_function_b_calls_own_helper()
    return helper()
end
