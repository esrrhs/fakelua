local function helper()
    return 11
end

function top_level_local_function_a_calls_own_helper()
    return helper()
end
