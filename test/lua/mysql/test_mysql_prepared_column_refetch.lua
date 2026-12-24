
package "MysqlBig"
function on_connect(conn, err, success)
    local st = get_global_obj("mysql_big_st")
    if (success == 1 or success == true) and err == nil then st.ok = st.ok + 1 end
    st.done = true
end
function on_prep(conn, err, result)
    local st = get_global_obj("mysql_big_st")
    if err == nil and result ~= nil then
        st.stmt_id = (type(result) == "table" and result.stmt_id) or result
        st.ok = st.ok + 1
    end
    st.done = true
end
function on_exec(conn, err, result)
    local st = get_global_obj("mysql_big_st")
    if err == nil and type(result) == "table" then
        local rows = result.rows or result
        st.ok = st.ok + 1
        st.len = -1
        if type(rows) == "table" and type(rows[1]) == "table" then
            local cell = rows[1].v or rows[1][1]
            if type(cell) == "string" then st.len = #cell end
        end
    else
        st.err = tostring(err)
    end
    st.done = true
end
local function wait_done(st)
    st.done = false
    for i = 1, 3000 do
        runtime.tick()
        if st.done then return true end
        os.sleep(1)
    end
    return false
end
function run_big()
    local st = new_global_obj("mysql_big_st", "state")
    st.done = false
    st.ok = 0
    st.stmt_id = 0
    st.len = 0
    local conn = mysql.connect({host = "127.0.0.1", port = 3306, user = "root", password = "root", db = "test"}, "MysqlBig.on_connect")
    if not wait_done(st) then return -1 end
    conn:stmt_prepare("SELECT REPEAT('y', 1500000) AS v", "MysqlBig.on_prep")
    if not wait_done(st) then return -2 end
    conn:stmt_execute(st.stmt_id, {}, "MysqlBig.on_exec")
    if not wait_done(st) then return -3 end
    conn:close()
    print("BIG", st.ok, st.len, st.err)
    return st.ok
end
