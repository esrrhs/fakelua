// log module: log.trace, log.debug, log.info, log.warn, log.error, log.critical, log.set_level, log.set_file
package main;

static FILE *g_fl_log_fp = (FILE *) 0;

static const char *fl_log_level_name(int lvl) {
    if (lvl <= 0) return "TRACE";
    if (lvl == 1) return "DEBUG";
    if (lvl == 2) return "INFO";
    if (lvl == 3) return "WARN";
    if (lvl == 4) return "ERROR";
    return "CRITICAL";
}

static CVar fl_log_emit(FakeluaState *s, CVar args_multi, int level) {
    int argc = flcc_argc(args_multi);
    if (argc < 1) FakeluaThrowError((State *) s, "bad argument #1 to 'log' (message expected)");
    if (level < s->log_level) return flcc_nil();
    StrBuf sb;
    sb.init();
    for (int i = 0; i < argc; ++i) {
        if (i > 0) sb.push_char('\t');
        CVar a = flcc_arg(args_multi, i);
        if (a.type_ == VAR_NIL) sb.append("nil");
        else if (a.type_ == VAR_BOOL) sb.append(cvar_b(a) ? "true" : "false");
        else if (a.type_ == VAR_INT) sb.append_int(cvar_i(a));
        else if (a.type_ == VAR_FLOAT) {
            char buf[64];
            snprintf(buf, sizeof(buf), "%.14g", cvar_f(a));
            sb.append(buf);
        } else if (a.type_ == VAR_STRING && cvar_s(a)) {
            VarString *vs = cvar_s(a);
            sb.append_n(vs->data_, (size_t) vs->size_);
        } else {
            char buf[32];
            snprintf(buf, sizeof(buf), "[%d]", a.type_);
            sb.append(buf);
        }
    }
    FILE *out = g_fl_log_fp ? g_fl_log_fp : stderr;
    fprintf(out, "[%s] [script] %s\n", fl_log_level_name(level), sb.data);
    fflush(out);
    sb.destroy();
    return flcc_nil();
}

static CVar fl_log_trace(VarClosure *cl, CVar args) { (void) cl; return fl_log_emit(g_active_state, args, 0); }
static CVar fl_log_debug(VarClosure *cl, CVar args) { (void) cl; return fl_log_emit(g_active_state, args, 1); }
static CVar fl_log_info(VarClosure *cl, CVar args) { (void) cl; return fl_log_emit(g_active_state, args, 2); }
static CVar fl_log_warn(VarClosure *cl, CVar args) { (void) cl; return fl_log_emit(g_active_state, args, 3); }
static CVar fl_log_error(VarClosure *cl, CVar args) { (void) cl; return fl_log_emit(g_active_state, args, 4); }
static CVar fl_log_critical(VarClosure *cl, CVar args) { (void) cl; return fl_log_emit(g_active_state, args, 5); }

static CVar fl_log_set_level(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    CVar a0 = flcc_arg(args, 0);
    if (a0.type_ != VAR_INT) FakeluaThrowError((State *) s, "bad argument #1 to 'log.set_level' (integer expected)");
    s->log_level = (int) cvar_i(a0);
    return flcc_nil();
}

static CVar fl_log_set_file(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    int len = 0;
    const char *path_raw = fl_check_str_arg(s, args, 0, "log.set_file", &len);
    const char *path = fl_arena_cstr(s, path_raw, len);
    if (g_fl_log_fp) { fclose(g_fl_log_fp); g_fl_log_fp = (FILE *) 0; }
    if (len > 0) {
        g_fl_log_fp = fopen(path, "a");
        if (!g_fl_log_fp) FakeluaThrowError((State *) s, "log.set_file: failed to open file");
    }
    return flcc_nil();
}

void fl_register_lib_log(FakeluaState *s) {
    CVar t = fl_table_new(s);
    fl_table_set_fn(s, t, "trace", fl_log_trace);
    fl_table_set_fn(s, t, "debug", fl_log_debug);
    fl_table_set_fn(s, t, "info", fl_log_info);
    fl_table_set_fn(s, t, "warn", fl_log_warn);
    fl_table_set_fn(s, t, "error", fl_log_error);
    fl_table_set_fn(s, t, "critical", fl_log_critical);
    fl_table_set_fn(s, t, "set_level", fl_log_set_level);
    fl_table_set_fn(s, t, "set_file", fl_log_set_file);
    flcc_set_global(s, "log", t);
}
