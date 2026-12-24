
package "RedisBadHost"
function on_connect(conn, err, success)
    local st = get_global_obj("redis_bad_host_st")
    st.err = tostring(err)
    st.done = true
end
function run_bad_host()
    local st = new_global_obj("redis_bad_host_st", "state")
    st.done = false
    redis.connect({host = "256.256.256.256", port = 6379, timeout_ms = 500}, "RedisBadHost.on_connect")
    for i = 1, 2000 do
        runtime.tick()
        if st.done then break end
        os.sleep(1)
    end
    if not st.done then return -1 end
    if not string.find(st.err, "connect failed", 1, true) then return -2 end
    return 1
end
