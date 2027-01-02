// sqlite module: sqlite.open, db:exec/prepare/last_insert_rowid/changes/close, stmt:bind/step/reset/columns/close
// Loads libsqlite3.so.0 via dlopen (zero extra link flags!).
package main;

typedef int (*FlSqOpenFn)(const char *, void **);
typedef int (*FlSqCloseFn)(void *);
typedef int (*FlSqPrepFn)(void *, const char *, int, void **, const char **);
typedef int (*FlSqStepFn)(void *);
typedef int (*FlSqFinFn)(void *);
typedef int (*FlSqResetFn)(void *);
typedef int (*FlSqClearBindFn)(void *);
typedef int (*FlSqColCntFn)(void *);
typedef int (*FlSqColTypeFn)(void *, int);
typedef uintptr_t (*FlSqColNameFn)(void *, int);
typedef int64_t (*FlSqColInt64Fn)(void *, int);
typedef double (*FlSqColDoubleFn)(void *, int);
typedef uintptr_t (*FlSqColTextFn)(void *, int);
typedef int (*FlSqColBytesFn)(void *, int);
typedef int (*FlSqBindNullFn)(void *, int);
typedef int (*FlSqBindInt64Fn)(void *, int, int64_t);
typedef int (*FlSqBindDoubleFn)(void *, int, double);
typedef int (*FlSqBindIntFn)(void *, int, int);
typedef int (*FlSqBindTextFn)(void *, int, const char *, int, uintptr_t);
typedef uintptr_t (*FlSqErrmsgFn)(void *);
typedef int64_t (*FlSqLastRowidFn)(void *);
typedef int (*FlSqChangesFn)(void *);

static void *g_fl_libsq = (void *) 0;
static FlSqOpenFn g_sq_open = (FlSqOpenFn) 0;
static FlSqCloseFn g_sq_close = (FlSqCloseFn) 0;
static FlSqPrepFn g_sq_prep = (FlSqPrepFn) 0;
static FlSqStepFn g_sq_step = (FlSqStepFn) 0;
static FlSqFinFn g_sq_fin = (FlSqFinFn) 0;
static FlSqResetFn g_sq_reset = (FlSqResetFn) 0;
static FlSqClearBindFn g_sq_clear_bind = (FlSqClearBindFn) 0;
static FlSqColCntFn g_sq_col_cnt = (FlSqColCntFn) 0;
static FlSqColTypeFn g_sq_col_type = (FlSqColTypeFn) 0;
static FlSqColNameFn g_sq_col_name = (FlSqColNameFn) 0;
static FlSqColInt64Fn g_sq_col_int64 = (FlSqColInt64Fn) 0;
static FlSqColDoubleFn g_sq_col_double = (FlSqColDoubleFn) 0;
static FlSqColTextFn g_sq_col_text = (FlSqColTextFn) 0;
static FlSqColBytesFn g_sq_col_bytes = (FlSqColBytesFn) 0;
static FlSqBindNullFn g_sq_bind_null = (FlSqBindNullFn) 0;
static FlSqBindInt64Fn g_sq_bind_int64 = (FlSqBindInt64Fn) 0;
static FlSqBindDoubleFn g_sq_bind_double = (FlSqBindDoubleFn) 0;
static FlSqBindIntFn g_sq_bind_int = (FlSqBindIntFn) 0;
static FlSqBindTextFn g_sq_bind_text = (FlSqBindTextFn) 0;
static FlSqErrmsgFn g_sq_errmsg = (FlSqErrmsgFn) 0;
static FlSqLastRowidFn g_sq_last_rowid = (FlSqLastRowidFn) 0;
static FlSqChangesFn g_sq_changes = (FlSqChangesFn) 0;

static void fl_load_libsqlite(FakeluaState *s) {
    if (g_fl_libsq) return;
    g_fl_libsq = dlopen("libsqlite3.so.0", FL_RTLD_LAZY);
    if (!g_fl_libsq) g_fl_libsq = dlopen("libsqlite3.so", FL_RTLD_LAZY);
    if (!g_fl_libsq) FakeluaThrowError((State *) s, "sqlite: libsqlite3.so.0 not available");
    g_sq_open = (FlSqOpenFn) dlsym(g_fl_libsq, "sqlite3_open");
    g_sq_close = (FlSqCloseFn) dlsym(g_fl_libsq, "sqlite3_close");
    g_sq_prep = (FlSqPrepFn) dlsym(g_fl_libsq, "sqlite3_prepare_v2");
    g_sq_step = (FlSqStepFn) dlsym(g_fl_libsq, "sqlite3_step");
    g_sq_fin = (FlSqFinFn) dlsym(g_fl_libsq, "sqlite3_finalize");
    g_sq_reset = (FlSqResetFn) dlsym(g_fl_libsq, "sqlite3_reset");
    g_sq_clear_bind = (FlSqClearBindFn) dlsym(g_fl_libsq, "sqlite3_clear_bindings");
    g_sq_col_cnt = (FlSqColCntFn) dlsym(g_fl_libsq, "sqlite3_column_count");
    g_sq_col_type = (FlSqColTypeFn) dlsym(g_fl_libsq, "sqlite3_column_type");
    g_sq_col_name = (FlSqColNameFn) dlsym(g_fl_libsq, "sqlite3_column_name");
    g_sq_col_int64 = (FlSqColInt64Fn) dlsym(g_fl_libsq, "sqlite3_column_int64");
    g_sq_col_double = (FlSqColDoubleFn) dlsym(g_fl_libsq, "sqlite3_column_double");
    g_sq_col_text = (FlSqColTextFn) dlsym(g_fl_libsq, "sqlite3_column_text");
    g_sq_col_bytes = (FlSqColBytesFn) dlsym(g_fl_libsq, "sqlite3_column_bytes");
    g_sq_bind_null = (FlSqBindNullFn) dlsym(g_fl_libsq, "sqlite3_bind_null");
    g_sq_bind_int64 = (FlSqBindInt64Fn) dlsym(g_fl_libsq, "sqlite3_bind_int64");
    g_sq_bind_double = (FlSqBindDoubleFn) dlsym(g_fl_libsq, "sqlite3_bind_double");
    g_sq_bind_int = (FlSqBindIntFn) dlsym(g_fl_libsq, "sqlite3_bind_int");
    g_sq_bind_text = (FlSqBindTextFn) dlsym(g_fl_libsq, "sqlite3_bind_text");
    g_sq_errmsg = (FlSqErrmsgFn) dlsym(g_fl_libsq, "sqlite3_errmsg");
    g_sq_last_rowid = (FlSqLastRowidFn) dlsym(g_fl_libsq, "sqlite3_last_insert_rowid");
    g_sq_changes = (FlSqChangesFn) dlsym(g_fl_libsq, "sqlite3_changes");
}

static CVar fl_sq_col_to_cvar(FakeluaState *s, void *stmt, int i) {
    int t = g_sq_col_type(stmt, i);
    if (t == 1) return flcc_int(g_sq_col_int64(stmt, i));
    if (t == 2) return flcc_float(g_sq_col_double(stmt, i));
    if (t == 3 || t == 4) {
        const char *p = (const char *) g_sq_col_text(stmt, i);
        int n = g_sq_col_bytes(stmt, i);
        return flcc_string(s, p ? p : "", n);
    }
    return flcc_nil();
}

static void *fl_sq_get_db(FakeluaState *s, CVar self) {
    CVar ptr = fl_table_get_cstr(s, self, "__sq_db");
    if (ptr.type_ != VAR_INT || cvar_i(ptr) == 0) FakeluaThrowError((State *) s, "sqlite: database is closed");
    return (void *) (uintptr_t) cvar_i(ptr);
}

static void *fl_sq_get_stmt(FakeluaState *s, CVar self, void **out_db) {
    CVar ptr = fl_table_get_cstr(s, self, "__sq_stmt");
    if (ptr.type_ != VAR_INT || cvar_i(ptr) == 0) FakeluaThrowError((State *) s, "sqlite: statement is closed");
    if (out_db) {
        CVar dp = fl_table_get_cstr(s, self, "__sq_db");
        *out_db = (void *) (uintptr_t) cvar_i(dp);
    }
    return (void *) (uintptr_t) cvar_i(ptr);
}

static CVar fl_sq_stmt_bind(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    void *db = (void *) 0;
    void *stmt = fl_sq_get_stmt(s, flcc_arg(args, 0), &db);
    g_sq_clear_bind(stmt);
    int argc = flcc_argc(args);
    for (int i = 1; i < argc; ++i) {
        CVar a = flcc_arg(args, i);
        int rc = 0;
        if (a.type_ == VAR_NIL) rc = g_sq_bind_null(stmt, i);
        else if (a.type_ == VAR_INT) rc = g_sq_bind_int64(stmt, i, cvar_i(a));
        else if (a.type_ == VAR_FLOAT) rc = g_sq_bind_double(stmt, i, cvar_f(a));
        else if (a.type_ == VAR_BOOL) rc = g_sq_bind_int(stmt, i, cvar_b(a) ? 1 : 0);
        else if (a.type_ == VAR_STRING && cvar_s(a)) {
            VarString *vs = cvar_s(a);
            rc = g_sq_bind_text(stmt, i, vs->data_, vs->size_, (uintptr_t) (intptr_t) (-1));
        } else {
            FakeluaThrowError((State *) s, "sqlite: stmt:bind unsupported type");
        }
        if (rc != 0) {
            const char *em = db ? (const char *) g_sq_errmsg(db) : "bind error";
            FakeluaThrowError((State *) s, em);
        }
    }
    return flcc_nil();
}

static CVar fl_sq_stmt_step(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    void *db = (void *) 0;
    void *stmt = fl_sq_get_stmt(s, flcc_arg(args, 0), &db);
    int rc = g_sq_step(stmt);
    if (rc == 100) { // SQLITE_ROW
        int cols = g_sq_col_cnt(stmt);
        CVar row = fl_table_new(s);
        for (int i = 0; i < cols; ++i) {
            const char *cn = (const char *) g_sq_col_name(stmt, i);
            fl_table_rawset(s, cvar_t(row), fl_make_cstr(s, cn ? cn : ""), fl_sq_col_to_cvar(s, stmt, i));
        }
        return row;
    }
    if (rc == 101) return flcc_nil(); // SQLITE_DONE
    const char *em = db ? (const char *) g_sq_errmsg(db) : "step error";
    FakeluaThrowError((State *) s, em);
    return flcc_nil();
}

static CVar fl_sq_stmt_reset(VarClosure *cl, CVar args) {
    (void) cl;
    void *stmt = fl_sq_get_stmt(g_active_state, flcc_arg(args, 0), (void **) 0);
    g_sq_reset(stmt);
    return flcc_nil();
}

static CVar fl_sq_stmt_columns(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    void *stmt = fl_sq_get_stmt(s, flcc_arg(args, 0), (void **) 0);
    int cols = g_sq_col_cnt(stmt);
    CVar tbl = fl_table_new(s);
    for (int i = 0; i < cols; ++i) {
        const char *cn = (const char *) g_sq_col_name(stmt, i);
        fl_table_rawset(s, cvar_t(tbl), flcc_int(i + 1), fl_make_cstr(s, cn ? cn : ""));
    }
    return tbl;
}

static CVar fl_sq_stmt_close(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    CVar self = flcc_arg(args, 0);
    CVar ptr = fl_table_get_cstr(s, self, "__sq_stmt");
    if (ptr.type_ == VAR_INT && cvar_i(ptr) != 0) {
        g_sq_fin((void *) (uintptr_t) cvar_i(ptr));
        fl_table_set_int(s, self, "__sq_stmt", 0);
    }
    return flcc_nil();
}

static CVar fl_sq_db_exec(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    void *db = fl_sq_get_db(s, flcc_arg(args, 0));
    int len = 0;
    const char *sql_raw = fl_check_str_arg(s, args, 1, "db:exec", &len);
    const char *sql = fl_arena_cstr(s, sql_raw, len);
    const char *p = sql;
    const char *end = sql + len;
    CVar last_tbl = flcc_nil();
    bool have_rows = false;
    while (p < end) {
        void *stmt = (void *) 0;
        const char *tail = (const char *) 0;
        int rc = g_sq_prep(db, p, (int) (end - p), &stmt, &tail);
        if (rc != 0) {
            if (stmt) g_sq_fin(stmt);
            const char *em = (const char *) g_sq_errmsg(db);
            FakeluaThrowError((State *) s, em ? em : "sqlite: db:exec error");
        }
        if (!stmt) break;
        int cols = g_sq_col_cnt(stmt);
        if (cols > 0) {
            CVar tbl = fl_table_new(s);
            int64_t ridx = 1;
            while (true) {
                rc = g_sq_step(stmt);
                if (rc == 100) {
                    CVar row = fl_table_new(s);
                    for (int i = 0; i < cols; ++i) {
                        const char *cn = (const char *) g_sq_col_name(stmt, i);
                        fl_table_rawset(s, cvar_t(row), fl_make_cstr(s, cn ? cn : ""), fl_sq_col_to_cvar(s, stmt, i));
                    }
                    fl_table_rawset(s, cvar_t(tbl), flcc_int(ridx++), row);
                } else if (rc == 101) {
                    break;
                } else {
                    g_sq_fin(stmt);
                    const char *em = (const char *) g_sq_errmsg(db);
                    FakeluaThrowError((State *) s, em ? em : "sqlite: db:exec step error");
                }
            }
            last_tbl = tbl;
            have_rows = true;
        } else {
            rc = g_sq_step(stmt);
            if (rc != 101) {
                g_sq_fin(stmt);
                const char *em = (const char *) g_sq_errmsg(db);
                FakeluaThrowError((State *) s, em ? em : "sqlite: db:exec step error");
            }
        }
        g_sq_fin(stmt);
        if (!tail || tail <= p) break;
        p = tail;
    }
    return have_rows ? last_tbl : flcc_nil();
}

static CVar fl_sq_db_prepare(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    void *db = fl_sq_get_db(s, flcc_arg(args, 0));
    int len = 0;
    const char *sql_raw = fl_check_str_arg(s, args, 1, "db:prepare", &len);
    const char *sql = fl_arena_cstr(s, sql_raw, len);
    void *stmt = (void *) 0;
    int rc = g_sq_prep(db, sql, len, &stmt, (const char **) 0);
    if (rc != 0) {
        if (stmt) g_sq_fin(stmt);
        const char *em = (const char *) g_sq_errmsg(db);
        FakeluaThrowError((State *) s, em ? em : "sqlite: db:prepare error");
    }
    if (!stmt) FakeluaThrowError((State *) s, "sqlite: db:prepare: empty SQL statement");
    CVar obj = fl_table_new(s);
    fl_table_set_int(s, obj, "__sq_db", (int64_t) (uintptr_t) db);
    fl_table_set_int(s, obj, "__sq_stmt", (int64_t) (uintptr_t) stmt);
    fl_table_set_fn(s, obj, "bind", fl_sq_stmt_bind);
    fl_table_set_fn(s, obj, "step", fl_sq_stmt_step);
    fl_table_set_fn(s, obj, "reset", fl_sq_stmt_reset);
    fl_table_set_fn(s, obj, "columns", fl_sq_stmt_columns);
    fl_table_set_fn(s, obj, "close", fl_sq_stmt_close);
    return obj;
}

static CVar fl_sq_db_last_rowid(VarClosure *cl, CVar args) {
    (void) cl;
    void *db = fl_sq_get_db(g_active_state, flcc_arg(args, 0));
    return flcc_int(g_sq_last_rowid(db));
}

static CVar fl_sq_db_changes(VarClosure *cl, CVar args) {
    (void) cl;
    void *db = fl_sq_get_db(g_active_state, flcc_arg(args, 0));
    return flcc_int((int64_t) g_sq_changes(db));
}

static CVar fl_sq_db_close(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    CVar self = flcc_arg(args, 0);
    CVar ptr = fl_table_get_cstr(s, self, "__sq_db");
    if (ptr.type_ == VAR_INT && cvar_i(ptr) != 0) {
        g_sq_close((void *) (uintptr_t) cvar_i(ptr));
        fl_table_set_int(s, self, "__sq_db", 0);
    }
    return flcc_nil();
}

static CVar fl_sqlite_open(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    fl_load_libsqlite(s);
    int len = 0;
    const char *path = fl_check_str_arg(s, args, 0, "sqlite.open", &len);
    char *cpath = (char *) malloc((size_t) len + 1);
    memcpy(cpath, path, (size_t) len);
    cpath[len] = 0;
    void *db = (void *) 0;
    int rc = g_sq_open(cpath, &db);
    free(cpath);
    if (rc != 0 || !db) {
        if (db) g_sq_close(db);
        FakeluaThrowError((State *) s, "sqlite.open: failed to open database");
    }
    CVar obj = fl_table_new(s);
    fl_table_set_int(s, obj, "__sq_db", (int64_t) (uintptr_t) db);
    fl_table_set_fn(s, obj, "exec", fl_sq_db_exec);
    fl_table_set_fn(s, obj, "prepare", fl_sq_db_prepare);
    fl_table_set_fn(s, obj, "last_insert_rowid", fl_sq_db_last_rowid);
    fl_table_set_fn(s, obj, "changes", fl_sq_db_changes);
    fl_table_set_fn(s, obj, "close", fl_sq_db_close);
    return obj;
}

void fl_register_lib_sqlite(FakeluaState *s) {
    CVar t = fl_table_new(s);
    fl_table_set_fn(s, t, "open", fl_sqlite_open);
    flcc_set_global(s, "sqlite", t);
}
