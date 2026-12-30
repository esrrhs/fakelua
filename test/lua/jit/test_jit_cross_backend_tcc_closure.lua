local tcc_closures = {
    thrower = function()
        error("boom from tcc")
    end,
    adder = function(x)
        return x + 1
    end,
}

function get_tcc_thrower()
    return tcc_closures.thrower
end

function get_tcc_adder()
    return tcc_closures.adder
end
