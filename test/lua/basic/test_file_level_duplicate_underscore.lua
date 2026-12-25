local _ = 1
local _ = _ + 4
local _, _, x = 8, 9, 10

function test_file_level_duplicate_underscore()
    return _ + x
end

function test_local_underscore_shadows_file_underscore()
    local _ = 20
    return _
end

function test_param_underscore_shadows_file_underscore(_)
    return _
end
