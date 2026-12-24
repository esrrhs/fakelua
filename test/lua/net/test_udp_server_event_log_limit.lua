
package "NetEvents"
function run_events()
    local server = net.udp_server({ ip = "127.0.0.1", port = 0 })
    local port = server:get_port()
    local client = net.udp_client({ ip = "127.0.0.1", port = port })
    for i = 1, 1200 do
        client:send("p" .. i)
        runtime.tick()
    end
    for i = 1, 200 do runtime.tick() end
    local recv = server:get_recv_count()
    local events = server:get_events()
    local n = 0
    if type(events) == "table" then for _ in pairs(events) do n = n + 1 end end
    server:close()
    client:close()
    print("NET EVENTS", recv, n)
    if recv < 1024 then return -1 end
    return 1
end
