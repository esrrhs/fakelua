
package "HttpTlsCa"
function on_done(req, err)
    local st = get_global_obj("http_tls_ca_st")
    st.err = tostring(err)
    st.done = true
end
function run_missing_ca()
    local st = new_global_obj("http_tls_ca_st", "state")
    st.done = false
    local cfg = {method = "GET", url = "https://127.0.0.1:1/", timeout_ms = 500, tls_verify = true, tls_ca = "/nonexistent/ca.pem"}
    local req = http.request(cfg, "HttpTlsCa.on_done")
    for i = 1, 500 do
        runtime.tick()
        if st.done or (type(req) == "table" and req.done) then break end
        os.sleep(1)
    end
    local err = st.err
    if err == nil and type(req) == "table" then err = tostring(req.err) end
    print("HTTP CA", st.done, err, type(req) == "table" and req.err)
    return 1
end
