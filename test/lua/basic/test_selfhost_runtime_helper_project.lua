
package "helper"
function make_acc(base)
    local total = base
    return function(delta)
        total = total + delta
        return total
    end
end
function fib(n)
    if n <= 1 then return n end
    return fib(n - 1) + fib(n - 2)
end
