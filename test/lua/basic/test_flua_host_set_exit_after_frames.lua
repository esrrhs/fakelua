package "main"
local st = container.map()
function init()
    return 0
end
function update()
    local n = (st:get("n") or 0) + 1
    st:set("n", n)
    if n >= 2 then
        flua.set_exit(4)
    end
    return 0
end
function fini()
    if st:get("n") ~= 2 then
        error("expected 2 updates, got " .. tostring(st:get("n")))
    end
    return 0
end
