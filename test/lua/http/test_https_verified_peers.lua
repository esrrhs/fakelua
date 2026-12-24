package "main"
local CERT_PATH = "__CERT_PATH__"
local KEY_PATH = "__KEY_PATH__"
local results = {}
function on_verified_client(req, err, resp)
    req.done = true
    req.err = err
    if resp ~= nil then req.status = resp.status; req.body = resp.body end
end
local function fetch(srv_ip, url, opts)
    local cfg = {ip = srv_ip, port = 0, tls = true, cert = CERT_PATH, key = KEY_PATH}
    local srv = http.server(cfg)
    srv:dispatch("on_server")
    local port = srv.port
    if port == nil or port == 0 then port = srv:get_port() end
    if port == nil or port == 0 then srv:close(); return nil, "no port" end
    opts.url = url .. tostring(port) .. "/ping"
    opts.timeout_ms = 3000
    local req = http.request(opts, "on_verified_client")
    for i = 1, 3000 do
        runtime.tick()
        if req.done then break end
        os.sleep(1)
    end
    srv:close()
    return req, nil
end
function on_server(typ, connid, req)
    if typ ~= "request" then return end
    return {status = 200, body = "hello:" .. tostring(req.path)}
end
function test_https_verified_peers()
    local ip_req = fetch("127.0.0.1", "https://127.0.0.1:", {tls_verify = true, tls_ca = CERT_PATH})
    local ip_ok = ip_req ~= nil and ip_req.done and ip_req.err == nil and ip_req.status == 200 and ip_req.body == "hello:/ping"
    local name_req = fetch("127.0.0.1", "https://localhost:", {tls_verify = true, tls_ca = CERT_PATH})
    local name_done = name_req ~= nil and name_req.done
    local default_req = fetch("127.0.0.1", "https://127.0.0.1:", {tls_verify = true})
    local default_done = default_req ~= nil and default_req.done
    local v6_started, v6_req = pcall(fetch, "::1", "https://[::1]:", {tls_verify = true, tls_ca = CERT_PATH})
    if not v6_started then v6_req = nil end
    local v6_done = v6_req == nil or v6_req.done
    if not ip_ok then return -1 end
    if not name_done then return -2 end
    if not default_done then return -3 end
    if not v6_done then return -4 end
    return 1
end
