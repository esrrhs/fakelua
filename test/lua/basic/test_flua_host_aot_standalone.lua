package "main"
function init()
    local a = flua.args()
    print("AOT-INIT", #a)
    if #a > 0 then
        print("AOT-ARG", a[1])
    end
    flua.set_exit(7)
    return 0
end
function fini()
    print("AOT-FINI")
    return 0
end
