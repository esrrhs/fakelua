
        function udp_server_directive(kind, connid, data, length, reason)
            if kind == "recv" then
                if data == "start" then return "echo", "server-reply" end
                assert(data == "client-echo")
                connected_udp_seen()
                return "close", nil
            end
            return nil
        end
        function udp_client_directive(kind, connid, data, length, reason)
            if kind == "recv" then
                assert(data == "server-reply")
                return "echo", "client-echo"
            end
            return nil
        end
        function connected_udp_directive_contract()
            local server = net.udp_server({ip = "127.0.0.1", port = 0})
            local client = net.udp_client({ip = "127.0.0.1", port = server:get_port()})
            server:dispatch("udp_server_directive")
            client:dispatch("udp_client_directive")
            assert(client:send("start"))
            for i = 1, 1000 do
                runtime.tick()
                if connected_udp_done() then break end
                os.sleep(1)
            end
            client:close()
            server:close()
            assert(connected_udp_done())
            return 1
        end
    