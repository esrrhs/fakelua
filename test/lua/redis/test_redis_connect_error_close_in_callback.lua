
package "RedisEdge"

function on_bad_conn(conn, err, success)
    local st = get_global_obj("redis_edge_st")
    if (success == 0 or not success) and err ~= nil then
        st.ok = st.ok + 1
    end
    st.done = true
end

function on_ping(conn, err, result)
    local st = get_global_obj("redis_edge_st")
    if err == nil and result ~= nil then
        st.ok = st.ok + 1
    end
    conn:close()
    st.done = true
end

function on_good_conn(conn, err, success)
    local st = get_global_obj("redis_edge_st")
    if (success == 1 or success == true) and err == nil then
        st.ok = st.ok + 1
    end
    st.done = true
end

local function wait_done(st)
    st.done = false
    for i = 1, 2000 do
        runtime.tick()
        if st.done then return true end
        os.sleep(1)
    end
    return false
end

function run_edge_cases()
    local st = new_global_obj("redis_edge_st", "state")
    st.done = false
    st.ok = 0

    local bad = redis.connect({host = "127.0.0.1", port = 1}, "RedisEdge.on_bad_conn")
    wait_done(st)
    bad:close()

    local conn = redis.connect({host = "127.0.0.1", port = 6379}, "RedisEdge.on_good_conn")
    if not wait_done(st) then return -1 end
    conn:command({"PING"}, "RedisEdge.on_ping")
    if not wait_done(st) then return -2 end
    runtime.tick()
    return st.ok
end
