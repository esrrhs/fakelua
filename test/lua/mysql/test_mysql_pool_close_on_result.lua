
        function pool_close_on_result(conn, err, result)
            assert(err == nil)
            assert(result[3][1][1] == 42)
            close_pool_from_callback()
        end
    