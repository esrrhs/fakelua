
package "MysqlEdge"

function on_bad_connect(conn, err, success)
    local st = get_global_obj("mysql_edge_st")
    if (success == 0 or not success) and err ~= nil then
        st.ok = st.ok + 1
    end
    st.done = true
end

function on_bad_query(conn, err, result)
    local st = get_global_obj("mysql_edge_st")
    if err ~= nil then
        st.ok = st.ok + 1
    end
    st.done = true
end

function on_bad_prep(conn, err, result)
    local st = get_global_obj("mysql_edge_st")
    if err ~= nil then
        st.ok = st.ok + 1
    end
    st.done = true
end

function on_exec_big(conn, err, result)
    local st = get_global_obj("mysql_edge_st")
    if err == nil and type(result) == "table" then
        st.ok = st.ok + 1
    end
    st.done = true
end

function on_prep_big(conn, err, result)
    local st = get_global_obj("mysql_edge_st")
    if err == nil and result ~= nil then
        st.stmt_id = (type(result) == "table" and result.stmt_id) or result
        st.ok = st.ok + 1
    end
    st.done = true
end

function on_good_connect(conn, err, success)
    local st = get_global_obj("mysql_edge_st")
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
    local st = new_global_obj("mysql_edge_st", "state")
    st.done = false
    st.ok = 0
    st.stmt_id = 0

    -- 1. Unreachable port connect error
    local bad = mysql.connect({host = "127.0.0.1", port = 1, user = "root", password = "root", db = "test"}, "MysqlEdge.on_bad_connect")
    wait_done(st)
    bad:close()

    -- 2. Live connection: invalid query SQL, invalid stmt_prepare SQL, and >256-byte prepared cell
    local conn = mysql.connect({host = "127.0.0.1", port = 3306, user = "root", password = "root", db = "test"}, "MysqlEdge.on_good_connect")
    if not wait_done(st) then return -1 end
    conn:query("SELECT FROM INVALID SYNTAX", "MysqlEdge.on_bad_query")
    if not wait_done(st) then return -2 end
    conn:stmt_prepare("SELECT FROM INVALID SYNTAX", "MysqlEdge.on_bad_prep")
    if not wait_done(st) then return -3 end
    conn:stmt_prepare("SELECT REPEAT('x', 600) AS v", "MysqlEdge.on_prep_big")
    if not wait_done(st) then return -4 end
    conn:stmt_execute(st.stmt_id, {}, "MysqlEdge.on_exec_big")
    if not wait_done(st) then return -5 end
    conn:close()
    return st.ok
end
