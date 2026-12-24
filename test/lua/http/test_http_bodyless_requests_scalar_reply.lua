
        function bodyless_http_handler(kind, connid, request)
            assert(kind == "request" and request.method == "GET" and request.body == "")
            if request.path == "/scalar" then return "scalar body" end
            return {status = 599, body = "custom body"}
        end
        function start_bodyless_http_server()
            local server = http.server({ip = "127.0.0.1", port = 19976})
            server:dispatch("bodyless_http_handler")
            return 1
        end
    