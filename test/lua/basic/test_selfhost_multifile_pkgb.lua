package "pkgb"
local base = 200
function helper()
    return base + pkga.helper()
end
function compute(v)
    return pkga.add(helper(), v)
end
