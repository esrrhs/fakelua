
        package "main"
        function test_udp_config_defaults()
            if pcall(function() return net.udp_client() end) then return -1 end
            local ok, server = pcall(function() return net.udp_server() end)
            if ok and server ~= nil then server:close() end
            local ok2, client = pcall(function() return net.udp_client({ip = "127.0.0.1", port = 19995}) end)
            if ok2 and client ~= nil then client:close() end
            return 1
        end
    