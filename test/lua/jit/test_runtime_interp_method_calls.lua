package "InterpMethod"
local function pair()
    return 10, 20
end
function combine_multi()
    return 1, 2, pair()
end
function test_combine_sum()
    local a, b, c, d = combine_multi()
    return a + b + c + d
end
function test_str_method_tail()
    local str = "abc"
    return str:upper()
end
function test_table_method_same_name_as_string()
    local obj = {}
    obj.base = 5
    obj.upper = function(self, x, y)
        return self.base + x + y
    end
    obj.sub = function(self, ...)
        local a, b = ...
        return self.base + a + b
    end
    local v1 = obj:upper(pair())
    local v2 = obj:sub(pair())
    return v1 + v2
end
function test_table_method_tail()
    local obj = {}
    obj.base = 7
    obj.upper = function(self, x)
        return self.base + x
    end
    return obj:upper(3)
end
function test_table_method_non_function_error()
    local obj = {}
    obj.upper = 123
    return obj:upper()
end
