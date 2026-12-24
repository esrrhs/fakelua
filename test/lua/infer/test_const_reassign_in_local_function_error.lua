
package "ConstErrLocalFn"
function outer()
    local x <const> = 1
    local function inner()
        x = 2
    end
    return inner()
end
