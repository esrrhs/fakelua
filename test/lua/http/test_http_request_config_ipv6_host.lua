package "main"
local CERT_PATH = "__CERT_PATH__"
function on_ipv6_client(req, err, resp)
    req.done = true
    req.err = err
end
function test_http_request_config_and_ipv6_host()
    if pcall(function() return http.request("http://127.0.0.1/", "cb") end) then return -1 end
    if pcall(function() return http.request(42) end) then return -2 end
    local ok, req = pcall(function()
        return http.request({url = "https://[::1]:9/ping", tls_verify = true, tls_ca = CERT_PATH, timeout_ms = 500}, "on_ipv6_client")
    end)
    if ok and req ~= nil then
        for i = 1, 600 do
            runtime.tick()
            if req.done then break end
            os.sleep(1)
        end
    end
    local ok2, req2 = pcall(function()
        return http.request({url = "https://[::1]:9/ping", tls_verify = false, timeout_ms = 500}, "on_ipv6_client")
    end)
    if ok2 and req2 ~= nil then
        for i = 1, 600 do
            runtime.tick()
            if req2.done then break end
            os.sleep(1)
        end
    end
    return 1
end
