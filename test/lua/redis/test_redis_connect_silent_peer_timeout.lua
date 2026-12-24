
package "RedisTimeout"
function on_timeout(conn, err, success)
    local st = get_global_obj("redis_timeout_st")
    st.err = tostring(err)
    if conn ~= nil then pcall(function() conn:close() end) end
    st.done = true
end
function run_timeout()
    local st = new_global_obj("redis_timeout_st", "state")
    st.done = false
    redis.connect({host = "127.0.0.1", port = 19991, timeout_ms = 50}, "RedisTimeout.on_timeout")
    for i = 1, 3000 do
        runtime.tick()
        if st.done then break end
        os.sleep(1)
    end
    print("REDIS TIMEOUT", st.done, st.err)
    if not st.done then return -1 end
    if not string.find(st.err, "timeout", 1, true) then return -2 end
    return 1
end
