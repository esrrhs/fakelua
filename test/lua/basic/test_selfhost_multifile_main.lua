package "main"
local function helper()
    return 10
end
function init()
    local ans = pkgb.compute(helper())
    print("MULTI_AOT", pkga.helper(), pkgb.helper(), ans)
    flua.set_exit(5)
    return 0
end
function fini()
    print("MULTI_FINI")
    return 0
end
