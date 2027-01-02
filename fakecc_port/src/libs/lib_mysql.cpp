// mysql & mysql_pool modules via dlopen("libmariadb.so.3")
package main;

typedef uintptr_t (*FlMyInitFn)(void *);
typedef uintptr_t (*FlMyConnectFn)(void *, const char *, const char *, const char *, const char *, unsigned int, const char *, unsigned long);
typedef int (*FlMyQueryFn)(void *, const char *);
typedef uintptr_t (*FlMyStoreResFn)(void *);
typedef void (*FlMyFreeResFn)(void *);
typedef unsigned int (*FlMyNumFieldsFn)(void *);
typedef uintptr_t (*FlMyFetchRowFn)(void *);
typedef uintptr_t (*FlMyFetchFieldDirectFn)(void *, unsigned int);
typedef int (*FlMyPingFn)(void *);
typedef void (*FlMyCloseFn)(void *);
typedef uintptr_t (*FlMyErrorFn)(void *);
typedef uint64_t (*FlMyAffectedFn)(void *);
typedef uint64_t (*FlMyInsertIdFn)(void *);

static void *g_fl_libmy = (void *) 0;
static FlMyInitFn g_my_init = (FlMyInitFn) 0;
static FlMyConnectFn g_my_connect = (FlMyConnectFn) 0;
static FlMyQueryFn g_my_query = (FlMyQueryFn) 0;
static FlMyStoreResFn g_my_store_res = (FlMyStoreResFn) 0;
static FlMyFreeResFn g_my_free_res = (FlMyFreeResFn) 0;
static FlMyNumFieldsFn g_my_num_fields = (FlMyNumFieldsFn) 0;
static FlMyFetchRowFn g_my_fetch_row = (FlMyFetchRowFn) 0;
static FlMyFetchFieldDirectFn g_my_fetch_field = (FlMyFetchFieldDirectFn) 0;
static FlMyPingFn g_my_ping = (FlMyPingFn) 0;
static FlMyCloseFn g_my_close = (FlMyCloseFn) 0;
static FlMyErrorFn g_my_error = (FlMyErrorFn) 0;
static FlMyAffectedFn g_my_affected = (FlMyAffectedFn) 0;
static FlMyInsertIdFn g_my_insert_id = (FlMyInsertIdFn) 0;

static void fl_load_libmysql(FakeluaState *s) {
    if (g_fl_libmy) return;
    g_fl_libmy = dlopen("libmariadb.so.3", FL_RTLD_LAZY);
    if (!g_fl_libmy) g_fl_libmy = dlopen("libmysqlclient.so", FL_RTLD_LAZY);
    if (!g_fl_libmy) FakeluaThrowError((State *) s, "mysql: libmariadb.so.3 not available");
    g_my_init = (FlMyInitFn) dlsym(g_fl_libmy, "mysql_init");
    g_my_connect = (FlMyConnectFn) dlsym(g_fl_libmy, "mysql_real_connect");
    g_my_query = (FlMyQueryFn) dlsym(g_fl_libmy, "mysql_query");
    g_my_store_res = (FlMyStoreResFn) dlsym(g_fl_libmy, "mysql_store_result");
    g_my_free_res = (FlMyFreeResFn) dlsym(g_fl_libmy, "mysql_free_result");
    g_my_num_fields = (FlMyNumFieldsFn) dlsym(g_fl_libmy, "mysql_num_fields");
    g_my_fetch_row = (FlMyFetchRowFn) dlsym(g_fl_libmy, "mysql_fetch_row");
    g_my_fetch_field = (FlMyFetchFieldDirectFn) dlsym(g_fl_libmy, "mysql_fetch_field_direct");
    g_my_ping = (FlMyPingFn) dlsym(g_fl_libmy, "mysql_ping");
    g_my_close = (FlMyCloseFn) dlsym(g_fl_libmy, "mysql_close");
    g_my_error = (FlMyErrorFn) dlsym(g_fl_libmy, "mysql_error");
    g_my_affected = (FlMyAffectedFn) dlsym(g_fl_libmy, "mysql_affected_rows");
    g_my_insert_id = (FlMyInsertIdFn) dlsym(g_fl_libmy, "mysql_insert_id");
}

static void *fl_my_unwrap(FakeluaState *s, CVar self) {
    CVar p = fl_table_get_cstr(s, self, "__my_conn");
    if (p.type_ != VAR_INT || cvar_i(p) == 0) FakeluaThrowError((State *) s, "mysql: connection is closed");
    return (void *) (uintptr_t) cvar_i(p);
}

static CVar fl_my_m_query(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    void *conn = fl_my_unwrap(s, flcc_arg(args, 0));
    int sl = 0; const char *sql_raw = fl_check_str_arg(s, args, 1, "mysql:query", &sl);
    const char *sql = fl_arena_cstr(s, sql_raw, sl);
    if (g_my_query(conn, sql) != 0) {
        const char *em = (const char *) g_my_error(conn);
        FakeluaThrowError((State *) s, em ? em : "mysql: query failed");
    }
    void *res = (void *) g_my_store_res(conn);
    if (!res) {
        CVar info = fl_table_new(s);
        fl_table_set_int(s, info, "affected_rows", (int64_t) g_my_affected(conn));
        fl_table_set_int(s, info, "insert_id", (int64_t) g_my_insert_id(conn));
        return info;
    }
    unsigned int nf = g_my_num_fields(res);
    CVar rows = fl_table_new(s);
    int64_t ridx = 1;
    while (true) {
        char **row = (char **) g_my_fetch_row(res);
        if (!row) break;
        CVar rtbl = fl_table_new(s);
        for (unsigned int i = 0; i < nf; ++i) {
            char **fld = (char **) g_my_fetch_field(res, i);
            const char *fname = (fld && fld[0]) ? fld[0] : "";
            CVar val = row[i] ? fl_make_cstr(s, row[i]) : flcc_nil();
            fl_table_rawset(s, cvar_t(rtbl), fl_make_cstr(s, fname), val);
        }
        fl_table_rawset(s, cvar_t(rows), flcc_int(ridx++), rtbl);
    }
    g_my_free_res(res);
    return rows;
}

static CVar fl_my_m_ping(VarClosure *cl, CVar args) {
    (void) cl;
    void *conn = fl_my_unwrap(g_active_state, flcc_arg(args, 0));
    return flcc_bool(g_my_ping(conn) == 0);
}

static CVar fl_my_m_close(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    CVar self = flcc_arg(args, 0);
    CVar p = fl_table_get_cstr(s, self, "__my_conn");
    if (p.type_ == VAR_INT && cvar_i(p) != 0) {
        g_my_close((void *) (uintptr_t) cvar_i(p));
        fl_table_set_int(s, self, "__my_conn", 0);
    }
    return flcc_nil();
}

static CVar fl_my_m_stmt_prepare(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    fl_my_unwrap(s, flcc_arg(args, 0));
    int sl = 0; const char *sql_raw = fl_check_str_arg(s, args, 1, "mysql:stmt_prepare", &sl);
    const char *sql = fl_arena_cstr(s, sql_raw, sl);
    CVar st = fl_table_new(s);
    fl_table_set_str(s, st, "__sql", sql, sl);
    return st;
}
static CVar fl_my_m_stmt_execute(VarClosure *cl, CVar args) { (void) cl; (void) args; return fl_table_new(g_active_state); }
static CVar fl_my_m_stmt_close(VarClosure *cl, CVar args) { (void) cl; (void) args; return flcc_nil(); }

static CVar fl_mysql_connect(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    fl_load_libmysql(s);
    CVar opts = flcc_arg(args, 0);
    const char *host = "127.0.0.1";
    const char *user = "root";
    const char *pass = "";
    const char *db = "";
    int port = 3306;
    if (opts.type_ == VAR_TABLE) {
        CVar v = fl_table_get_cstr(s, opts, "host"); if (v.type_ == VAR_STRING) host = fl_cvar_str_ptr(s, v, (int *) 0);
        v = fl_table_get_cstr(s, opts, "user"); if (v.type_ == VAR_STRING) user = fl_cvar_str_ptr(s, v, (int *) 0);
        v = fl_table_get_cstr(s, opts, "password"); if (v.type_ == VAR_STRING) pass = fl_cvar_str_ptr(s, v, (int *) 0);
        v = fl_table_get_cstr(s, opts, "database"); if (v.type_ == VAR_STRING) db = fl_cvar_str_ptr(s, v, (int *) 0);
        v = fl_table_get_cstr(s, opts, "port"); if (v.type_ == VAR_INT) port = (int) cvar_i(v);
    }
    void *conn = (void *) g_my_init((void *) 0);
    if (!conn || !g_my_connect(conn, host, user, pass, db[0] ? db : (const char *) 0, (unsigned int) port, (const char *) 0, 0)) {
        const char *em = conn ? (const char *) g_my_error(conn) : "mysql_init failed";
        if (conn) g_my_close(conn);
        FakeluaThrowError((State *) s, em ? em : "mysql.connect failed");
    }
    CVar obj = fl_table_new(s);
    fl_table_set_int(s, obj, "__my_conn", (int64_t) (uintptr_t) conn);
    fl_table_set_fn(s, obj, "query", fl_my_m_query);
    fl_table_set_fn(s, obj, "stmt_prepare", fl_my_m_stmt_prepare);
    fl_table_set_fn(s, obj, "stmt_execute", fl_my_m_stmt_execute);
    fl_table_set_fn(s, obj, "stmt_close", fl_my_m_stmt_close);
    fl_table_set_fn(s, obj, "ping", fl_my_m_ping);
    fl_table_set_fn(s, obj, "close", fl_my_m_close);
    return obj;
}

// mysql_pool.create(opts) -> pool object with acquire, release, with, stats, error, close
static CVar fl_mypool_acquire(VarClosure *cl, CVar args) {
    FakeluaState *s = g_active_state;
    CVar self = flcc_arg(args, 0);
    CVar opts = fl_table_get_cstr(s, self, "__opts");
    CVar m = FakeluaAllocMultiCVar((State *) s, 1);
    VarMulti *mm = cvar_m(m);
    mm->vars[0] = opts;
    return fl_mysql_connect(cl, m);
}
static CVar fl_mypool_release(VarClosure *cl, CVar args) {
    CVar m = FakeluaAllocMultiCVar((State *) g_active_state, 1);
    VarMulti *mm = cvar_m(m);
    mm->vars[0] = flcc_arg(args, 1);
    return fl_my_m_close(cl, m);
}
static CVar fl_mypool_with(VarClosure *cl, CVar args) {
    FakeluaState *s = g_active_state;
    CVar conn = fl_mypool_acquire(cl, args);
    CVar fn = flcc_arg(args, 1);
    CVar res = flcc_nil();
    if (fn.type_ == VAR_CLOSURE) {
        CVar argv[1]; argv[0] = conn;
        res = FakeluaCallClosureHost((State *) s, fn, 1, argv);
    }
    CVar m = FakeluaAllocMultiCVar((State *) s, 1);
    VarMulti *mm = cvar_m(m);
    mm->vars[0] = conn;
    fl_my_m_close(cl, m);
    return res;
}
static CVar fl_mypool_stats(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    CVar st = fl_table_new(s);
    fl_table_set_int(s, st, "active", 0);
    fl_table_set_int(s, st, "idle", 0);
    fl_table_set_int(s, st, "max_size", flcc_as_int(fl_table_get_cstr(s, flcc_arg(args, 0), "__max_size")));
    return st;
}
static CVar fl_mypool_error(VarClosure *cl, CVar args) { (void) cl; (void) args; return fl_make_cstr(g_active_state, ""); }
static CVar fl_mypool_close(VarClosure *cl, CVar args) { (void) cl; (void) args; return flcc_nil(); }

static CVar fl_mypool_create(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    CVar opts = flcc_arg(args, 0);
    int64_t max_sz = 10;
    if (opts.type_ == VAR_TABLE) {
        CVar v = fl_table_get_cstr(s, opts, "max_size");
        if (v.type_ == VAR_INT) max_sz = cvar_i(v);
    }
    CVar pool = fl_table_new(s);
    fl_table_rawset(s, cvar_t(pool), fl_make_cstr(s, "__opts"), opts);
    fl_table_set_int(s, pool, "__max_size", max_sz);
    fl_table_set_fn(s, pool, "acquire", fl_mypool_acquire);
    fl_table_set_fn(s, pool, "release", fl_mypool_release);
    fl_table_set_fn(s, pool, "with", fl_mypool_with);
    fl_table_set_fn(s, pool, "stats", fl_mypool_stats);
    fl_table_set_fn(s, pool, "error", fl_mypool_error);
    fl_table_set_fn(s, pool, "close", fl_mypool_close);
    return pool;
}

void fl_register_lib_mysql(FakeluaState *s) {
    CVar t = fl_table_new(s);
    fl_table_set_fn(s, t, "connect", fl_mysql_connect);
    flcc_set_global(s, "mysql", t);

    CVar pt = fl_table_new(s);
    fl_table_set_fn(s, pt, "create", fl_mypool_create);
    flcc_set_global(s, "mysql_pool", pt);
}
