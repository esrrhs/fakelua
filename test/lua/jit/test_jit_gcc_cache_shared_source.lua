
local text = "a\0\255\"\\\n中文"
local config = { value = 17, name = "shared" }
function cache_value(n) return config.value + n end
function cache_string() return text end
function cache_lookup(k) local t = {name="shared", value=23} return t[k] end
function cache_closure(n) return function(x) return n+x end end
function cache_run(n) local f=cache_closure(n) return f(3) end
