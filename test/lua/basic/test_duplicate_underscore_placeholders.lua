local function triple()
    return 1, 2, 3
end

local function discard_params(_, _, x)
    return x
end

local function discard_params_read_last(_, _)
    return _
end

function test_duplicate_underscore_placeholders()
    local _, _, x = triple()
    local _, _ = 4, 5
    local _ = 6
    local _ = 7
    local s = 0
    for _, _ in ipairs({10, 20}) do
        s = s + 1
    end
    local captured = discard_params_read_last(8, 9)
    return x + _ + s + discard_params(1, 2, 3) + captured
end
