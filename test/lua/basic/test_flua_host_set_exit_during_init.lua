package "main"
function init()
    flua.set_exit(9)
    return 0
end
function update()
    error("update must not run")
    return 0
end
function fini()
    return 0
end
