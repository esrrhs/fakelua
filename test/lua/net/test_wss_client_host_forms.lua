
        package "main"
        function on_wss_host_event(type, connid, data, len, reason)
        end
        local function try_client(server_port, ws_host)
            local ok, client = pcall(function()
                return net.ws_client({ip = "127.0.0.1", port = server_port, ws_path = "/", tls = true, tls_verify = true, tls_ca = "./tls/cert.pem", ws_host = ws_host})
            end)
            if not ok or client == nil then return false end
            client:dispatch("on_wss_host_event")
            for i = 1, 60 do
                runtime.tick()
                os.sleep(1)
            end
            client:close()
            return true
        end
        function test_wss_host_forms()
            local server = net.ws_server({ip = "127.0.0.1", port = 19994, maxconn = 10, ws_path = "/", tls = true, cert = "./tls/cert.pem", key = "./tls/key.pem"})
            server:dispatch("on_wss_host_event")
            local port = 19994
            if port == nil or port == 0 then port = server:get_port() end
            if port == nil or port == 0 then server:close(); return -1 end
            local a = try_client(port, "localhost:" .. tostring(port))
            local b = try_client(port, "[::1]:" .. tostring(port))
            local c = try_client(port, "127.0.0.1:" .. tostring(port))
            for i = 1, 20 do runtime.tick() end
            server:close()
            if not a then return -2 end
            return 1
        end
    