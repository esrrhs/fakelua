function top_level_local_function_other_file_cannot_call()
    local ok, err = pcall(function()
        return helper()
    end)
    if ok then
        return 0
    end
    if string.contains(tostring(err), "not found") then
        return 1
    end
    return 2
end
