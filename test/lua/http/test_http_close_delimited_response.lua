
        function close_delimited_http_done(req, err, response) record_close_delimited_http(req, err, response) end
        function start_close_delimited_http() return http.get("http://127.0.0.1:19975/", "close_delimited_http_done") end
    