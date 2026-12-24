
package "NetCloseInCb"
function on_server(type, connid, data, len, reason)
    if type == "recv" then
        local st = get_global_obj("net_close_cb_st")
        st.server:close()
        st.closed = st.closed + 1
    end
end
function run_close_in_cb()
    local st = new_global_obj("net_close_cb_st", "state")
    st.closed = 0
    local server = net.udp_server({ ip = "127.0.0.1", port = 0 })
    st.server = server
    server:dispatch("NetCloseInCb.on_server")
    local client = net.udp_client({ ip = "127.0.0.1", port = server:get_port() })
    client:send("hello")
    for i = 1, 100 do runtime.tick() end
    client:close()
    return st.closed
end
