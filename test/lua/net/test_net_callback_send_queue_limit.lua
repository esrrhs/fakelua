
        function queue_limit_contract(server, connid)
            assert(server:send(999999, "invalid destination"))
            for i = 1, 4095 do assert(server:send(connid, "")) end
            assert(not server:send(connid, "queue is bounded"))
        end
        function queue_server_factory()
            local server = net.server({ip = "127.0.0.1", port = 19989, framer = "raw"})
            server:dispatch("cpp_queue_pressure")
            return server
        end
        function queue_client_contract()
            local client = net.client({ip = "127.0.0.1", port = 19989, framer = "raw"})
            for i = 1, 1000 do
                runtime.tick()
                if queue_pressure_done() then break end
                os.sleep(1)
            end
            client:close()
            assert(queue_pressure_done())
            return 1
        end
    