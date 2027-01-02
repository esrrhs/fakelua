// event module: event.on, event.once, event.off, event.emit, event.clear, event.clear_all
package main;

typedef struct FlEventEntry {
    FakeluaState *owner;
    char *event_name;
    char *cb_name;
    CVar cb_closure;
    bool is_once;
    bool active;
} FlEventEntry;

static FlEventEntry *g_fl_events = (FlEventEntry *) 0;
static int g_fl_event_cnt = 0;
static int g_fl_event_cap = 0;

static void fl_event_add(FakeluaState *s, CVar args, bool is_once) {
    if (flcc_argc(args) < 2) FakeluaThrowError((State *) s, "event.on/once: event_name and callback expected");
    int nlen = 0;
    const char *ename = fl_check_str_arg(s, args, 0, "event", &nlen);
    CVar cb = flcc_arg(args, 1);
    if (g_fl_event_cnt >= g_fl_event_cap) {
        g_fl_event_cap = g_fl_event_cap ? g_fl_event_cap * 2 : 32;
        g_fl_events = (FlEventEntry *) realloc(g_fl_events, (size_t) g_fl_event_cap * sizeof(FlEventEntry));
    }
    FlEventEntry *e = &g_fl_events[g_fl_event_cnt++];
    e->owner = s;
    e->event_name = (char *) malloc((size_t) nlen + 1);
    memcpy(e->event_name, ename, (size_t) nlen);
    e->event_name[nlen] = 0;
    e->is_once = is_once;
    e->active = true;
    if (cb.type_ == VAR_CLOSURE) {
        e->cb_name = (char *) 0;
        e->cb_closure = cb;
    } else {
        int clen = 0;
        const char *cs = fl_cvar_str_ptr(s, cb, &clen);
        e->cb_name = (char *) malloc((size_t) clen + 1);
        memcpy(e->cb_name, cs, (size_t) clen);
        e->cb_name[clen] = 0;
        e->cb_closure = flcc_nil();
    }
}

static CVar fl_event_on(VarClosure *cl, CVar args) {
    (void) cl;
    fl_event_add(g_active_state, args, false);
    return flcc_nil();
}

static CVar fl_event_once(VarClosure *cl, CVar args) {
    (void) cl;
    fl_event_add(g_active_state, args, true);
    return flcc_nil();
}

static CVar fl_event_off(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    if (flcc_argc(args) < 2) FakeluaThrowError((State *) s, "event.off: event_name and callback expected");
    int nlen = 0;
    const char *ename = fl_check_str_arg(s, args, 0, "event.off", &nlen);
    CVar cb = flcc_arg(args, 1);
    for (int i = 0; i < g_fl_event_cnt; ++i) {
        FlEventEntry *e = &g_fl_events[i];
        if (!e->active || e->owner != s) continue;
        if (strcmp(e->event_name, ename) != 0) continue;
        if (cb.type_ == VAR_CLOSURE) {
            if (e->cb_closure.type_ == VAR_CLOSURE && e->cb_closure.raw_ == cb.raw_) e->active = false;
        } else {
            int clen = 0;
            const char *cs = fl_cvar_str_ptr(s, cb, &clen);
            if (e->cb_name && strcmp(e->cb_name, cs) == 0) e->active = false;
        }
    }
    return flcc_nil();
}

CVar fl_event_resolve_cb(FakeluaState *s, const char *name) {
    // Try direct global, or pkg.func
    const char *dot = strchr(name, '.');
    if (dot) {
        char pkg[128];
        size_t pl = (size_t) (dot - name);
        if (pl >= 127) pl = 127;
        memcpy(pkg, name, pl);
        pkg[pl] = 0;
        CVar pt = flcc_get_global(s, pkg);
        if (pt.type_ != VAR_TABLE) {
            char hbuf[160];
            hbuf[0] = '\x01';
            snprintf(hbuf + 1, sizeof(hbuf) - 1, "pkg:%s", pkg);
            pt = fl_table_rawget(cvar_t(s->globals), flcc_string(s, hbuf, (int) strlen(hbuf)));
        }
        if (pt.type_ == VAR_TABLE && cvar_t(pt)) {
            CVar fn = fl_table_get_cstr(s, pt, dot + 1);
            if (fn.type_ == VAR_CLOSURE) return fn;
        }
    }
    CVar g = flcc_get_global(s, name);
    if (g.type_ == VAR_CLOSURE) return g;
    return FakeluaGetPkgOrGlobal((State *) s, s->current_package, name);
}

static CVar fl_event_emit(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    int argc = flcc_argc(args);
    if (argc < 1) FakeluaThrowError((State *) s, "event.emit: event_name expected");
    int nlen = 0;
    const char *ename = fl_check_str_arg(s, args, 0, "event.emit", &nlen);

    int ev_argc = argc - 1;
    CVar *ev_argv = (CVar *) 0;
    if (ev_argc > 0) {
        ev_argv = (CVar *) malloc((size_t) ev_argc * sizeof(CVar));
        for (int i = 0; i < ev_argc; ++i) ev_argv[i] = flcc_arg(args, i + 1);
    }

    // Snapshot matching indices
    int snap_cnt = 0;
    int *snap = (int *) malloc((size_t) (g_fl_event_cnt + 1) * sizeof(int));
    for (int i = 0; i < g_fl_event_cnt; ++i) {
        FlEventEntry *e = &g_fl_events[i];
        if (e->active && e->owner == s && strcmp(e->event_name, ename) == 0) {
            snap[snap_cnt++] = i;
        }
    }
    for (int k = 0; k < snap_cnt; ++k) {
        int idx = snap[k];
        if (idx >= g_fl_event_cnt) continue;
        FlEventEntry *e = &g_fl_events[idx];
        if (!e->active) continue;
        if (e->is_once) e->active = false;
        CVar fn = (e->cb_closure.type_ == VAR_CLOSURE) ? e->cb_closure : fl_event_resolve_cb(s, e->cb_name);
        if (fn.type_ == VAR_CLOSURE) {
            FakeluaCallClosureHost((State *) s, fn, ev_argc, ev_argv);
        }
    }
    free(snap);
    if (ev_argv) free(ev_argv);
    return flcc_nil();
}

static CVar fl_event_clear(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    int nlen = 0;
    const char *ename = fl_check_str_arg(s, args, 0, "event.clear", &nlen);
    for (int i = 0; i < g_fl_event_cnt; ++i) {
        if (g_fl_events[i].active && g_fl_events[i].owner == s && strcmp(g_fl_events[i].event_name, ename) == 0) {
            g_fl_events[i].active = false;
        }
    }
    return flcc_nil();
}

static CVar fl_event_clear_all(VarClosure *cl, CVar args) {
    (void) cl; (void) args;
    FakeluaState *s = g_active_state;
    for (int i = 0; i < g_fl_event_cnt; ++i) {
        if (g_fl_events[i].owner == s) g_fl_events[i].active = false;
    }
    return flcc_nil();
}

void fl_register_lib_event(FakeluaState *s) {
    CVar t = fl_table_new(s);
    fl_table_set_fn(s, t, "on", fl_event_on);
    fl_table_set_fn(s, t, "once", fl_event_once);
    fl_table_set_fn(s, t, "off", fl_event_off);
    fl_table_set_fn(s, t, "emit", fl_event_emit);
    fl_table_set_fn(s, t, "clear", fl_event_clear);
    fl_table_set_fn(s, t, "clear_all", fl_event_clear_all);
    flcc_set_global(s, "event", t);
}
