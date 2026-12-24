
function colon_ok()
    local T = {}
    T.f = function(self, x)
        return x
    end
    if T:f(1) ~= 1 then return 1 end
    if T.f(T, 1) ~= 1 then return 2 end
    return 0
end
