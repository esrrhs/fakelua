
package "HttpStrFlag"
function on_done(req, err)
end
function run_string_flags()
    local ok_req = pcall(function()
        http.request({method = "GET", url = "https://127.0.0.1:1/", timeout_ms = 200, tls_verify = "yes", tls_ca = "/nonexistent/ca.pem"}, "HttpStrFlag.on_done")
    end)
    local ok_srv, srv = pcall(function()
        return http.server({port = 0, tls = "yes", cert = "/nonexistent/cert.pem", key = "/nonexistent/key.pem"})
    end)
    if ok_srv and type(srv) == "table" then pcall(function() srv:close() end) end
    for i = 1, 20 do runtime.tick() end
    return 1
end
