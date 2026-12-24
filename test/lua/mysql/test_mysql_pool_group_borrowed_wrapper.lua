
        function pool_group_factory()
            local pool = mysql_pool.create({host = "127.0.0.1", port = 3306,
                user = "root", password = "root", db = "test", pool_size = 1, heartbeat_ms = 0})
            local conn = nil
            for i = 1, 3000 do
                runtime.tick()
                conn = pool:acquire()
                if conn then break end
                os.sleep(1)
            end
            assert(conn ~= nil)
            return pool, conn
        end
        function borrowed_after_pool_destruction(conn)
            assert(conn:error() == nil)
            assert(not pcall(function() conn:query("SELECT 1", "unused_pool_callback") end))
            conn:close()
            return 1
        end
    