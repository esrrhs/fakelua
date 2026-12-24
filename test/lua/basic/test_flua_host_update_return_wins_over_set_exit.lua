package "main"
function init()
    return 0
end
function update()
    flua.set_exit(3)
    return 5
end
function fini()
    return 0
end
