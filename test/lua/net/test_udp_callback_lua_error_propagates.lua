
        package "main"
        function throwing_tcp_cb(kind, connid, data, length, reason)
            if kind == "recv" then
                error("net_cb_intentional_boom")
            end
            return nil
        end
        function run_tcp_cb_error()
            local srv = net.udp_server({ip = "127.0.0.1", port = 0})
            local cli = net.udp_client({ip = "127.0.0.1", port = srv:get_port()})
            srv:dispatch("throwing_tcp_cb")
            local caught = false
            local ok, err = pcall(function()
                for i = 1, 200 do
                    runtime.tick()
                    if i == 1 then cli:send("trigger") end
                    os.sleep(1)
                end
            end)
            cli:close()
            srv:close()
            if not ok and string.find(tostring(err), "net_cb_intentional_boom", 1, true) then
                caught = true
            end
            return caught and 1 or 0
        end
    