function call_non_function()
local s = "hello"
return string.sub(s, 1, 3)(s)
end