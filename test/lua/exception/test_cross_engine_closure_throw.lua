local function interp_leaf()
    error("cross_boom")
end
function make_interp_closure()
    return function()
        return (interp_leaf())
    end
end
function gcc_invoker(fn)
    return (fn())
end
function run_cross()
    return 0
end
