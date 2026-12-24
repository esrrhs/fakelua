
package "NetClientEcho"
function on_server(kind, connid, data, length, reason)
    local st = get_global_obj("net_client_echo_st")
    if kind == "recv" then
        st.server_recv = st.server_recv + 1
        st.last = data
        if data == "hi" then return "echo", "srv:" .. data end
    end
end
function on_client(kind, connid, data, length, reason)
    if kind == "recv" and data == "srv:hi" then return "echo", "cli:" .. data end
end
function run_client_echo()
    local st = new_global_obj("net_client_echo_st", "state")
    st.server_recv = 0
    st.last = ""
    local server = net.server({ ip = "127.0.0.1", port = 19981 })
    server:dispatch("NetClientEcho.on_server")
    local client = net.client({ ip = "127.0.0.1", port = 19981 })
    client:dispatch("NetClientEcho.on_client")
    for i = 1, 100 do runtime.tick() os.sleep(1) end
    client:send("hi")
    for i = 1, 300 do
        runtime.tick()
        if st.server_recv >= 2 then break end
        os.sleep(1)
    end
    local n = st.server_recv
    local last = st.last
    client:close()
    server:close()
    if n < 2 then return -1 end
    if last ~= "cli:srv:hi" then return -2 end
    return 1
end
