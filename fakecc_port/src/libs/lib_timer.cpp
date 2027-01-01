// timer module: timer.set, timer.del, timer.set_heartbeat, timer.register_obj_methods + fl_timer_tick_all
package main;

typedef struct FlTimerEntry {
    FakeluaState *owner;
    int64_t id;
    int64_t expire_ms;
    char *cb_name;
    CVar cb_closure;
    bool active;
} FlTimerEntry;

static FlTimerEntry *g_fl_timers = (FlTimerEntry *) 0;
static int g_fl_timer_cnt = 0;
static int g_fl_timer_cap = 0;
static int64_t g_fl_next_timer_id = 1;

static FakeluaState *g_fl_hb_owner = (FakeluaState *) 0;
static bool g_fl_hb_active = 0;
static int64_t g_fl_hb_interval_ms = 0;
static int64_t g_fl_hb_next_ms = 0;
static char g_fl_hb_cb[256];

static int64_t fl_now_ms(void) {
    fl_timespec ts;
    clock_gettime(FL_CLOCK_MONOTONIC, &ts);
    return (int64_t) ts.tv_sec * 1000LL + (int64_t) (ts.tv_nsec / 1000000L);
}

static CVar fl_timer_obj_get_int(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    CVar self = flcc_arg(args, 0);
    int klen = 0;
    const char *k = fl_check_str_arg(s, args, 1, "get_int", &klen);
    CVar v = fl_table_get_cstr(s, self, k);
    return (v.type_ == VAR_INT) ? v : flcc_int(0);
}

static CVar fl_timer_obj_set_int(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    CVar self = flcc_arg(args, 0);
    int klen = 0;
    const char *k = fl_check_str_arg(s, args, 1, "set_int", &klen);
    int64_t val = flcc_as_int(flcc_arg(args, 2));
    fl_table_set_int(s, self, k, val);
    return flcc_nil();
}

static CVar fl_timer_obj_add_int(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    CVar self = flcc_arg(args, 0);
    int klen = 0;
    const char *k = fl_check_str_arg(s, args, 1, "add_int", &klen);
    int64_t delta = flcc_as_int(flcc_arg(args, 2));
    CVar prev = fl_table_get_cstr(s, self, k);
    int64_t pv = (prev.type_ == VAR_INT) ? cvar_i(prev) : 0;
    fl_table_set_int(s, self, k, pv + delta);
    return flcc_nil();
}

static CVar fl_timer_register_obj_methods(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    CVar obj = flcc_arg(args, 0);
    if (obj.type_ != VAR_TABLE || !cvar_t(obj)) FakeluaThrowError((State *) s, "timer.register_obj_methods: object expected");
    fl_table_set_fn(s, obj, "get_int", fl_timer_obj_get_int);
    fl_table_set_fn(s, obj, "set_int", fl_timer_obj_set_int);
    fl_table_set_fn(s, obj, "add_int", fl_timer_obj_add_int);
    return flcc_nil();
}

static CVar fl_timer_set(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    if (flcc_argc(args) < 2) FakeluaThrowError((State *) s, "timer.set: delay_ms and callback expected");
    int64_t delay_ms = flcc_as_int(flcc_arg(args, 0));
    if (delay_ms < 0) delay_ms = 0;
    CVar cb = flcc_arg(args, 1);
    if (g_fl_timer_cnt >= g_fl_timer_cap) {
        g_fl_timer_cap = g_fl_timer_cap ? g_fl_timer_cap * 2 : 32;
        g_fl_timers = (FlTimerEntry *) realloc(g_fl_timers, (size_t) g_fl_timer_cap * sizeof(FlTimerEntry));
    }
    int64_t tid = g_fl_next_timer_id++;
    FlTimerEntry *e = &g_fl_timers[g_fl_timer_cnt++];
    e->owner = s;
    e->id = tid;
    e->expire_ms = fl_now_ms() + delay_ms;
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
    return flcc_int(tid);
}

static CVar fl_timer_del(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    int64_t tid = flcc_as_int(flcc_arg(args, 0));
    for (int i = 0; i < g_fl_timer_cnt; ++i) {
        if (g_fl_timers[i].active && g_fl_timers[i].owner == s && g_fl_timers[i].id == tid) {
            g_fl_timers[i].active = false;
            return flcc_bool(true);
        }
    }
    return flcc_bool(false);
}

static CVar fl_timer_set_heartbeat(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    if (flcc_argc(args) < 2) FakeluaThrowError((State *) s, "timer.set_heartbeat: interval_ms and func_name expected");
    int64_t iv = flcc_as_int(flcc_arg(args, 0));
    if (iv <= 0) FakeluaThrowError((State *) s, "timer.set_heartbeat: interval_ms must be positive");
    int flen = 0;
    const char *fn = fl_check_str_arg(s, args, 1, "timer.set_heartbeat", &flen);
    int cp = flen < 255 ? flen : 255;
    memcpy(g_fl_hb_cb, fn, (size_t) cp);
    g_fl_hb_cb[cp] = 0;
    g_fl_hb_owner = s;
    g_fl_hb_interval_ms = iv;
    g_fl_hb_next_ms = fl_now_ms() + iv;
    g_fl_hb_active = true;
    return flcc_nil();
}

void fl_timer_tick_all(FakeluaState *s) {
    int64_t now = fl_now_ms();
    int snap_cnt = 0;
    int *snap = (int *) malloc((size_t) (g_fl_timer_cnt + 1) * sizeof(int));
    for (int i = 0; i < g_fl_timer_cnt; ++i) {
        if (g_fl_timers[i].active && g_fl_timers[i].owner == s && g_fl_timers[i].expire_ms <= now) {
            snap[snap_cnt++] = i;
        }
    }
    for (int k = 0; k < snap_cnt; ++k) {
        int idx = snap[k];
        if (idx >= g_fl_timer_cnt || !g_fl_timers[idx].active) continue;
        g_fl_timers[idx].active = false;
        CVar fn = (g_fl_timers[idx].cb_closure.type_ == VAR_CLOSURE)
                      ? g_fl_timers[idx].cb_closure
                      : fl_event_resolve_cb(s, g_fl_timers[idx].cb_name);
        if (fn.type_ == VAR_CLOSURE) {
            FakeluaCallClosureHost((State *) s, fn, 0, (const CVar *) 0);
        }
    }
    free(snap);
    if (g_fl_hb_active && g_fl_hb_owner == s && now >= g_fl_hb_next_ms) {
        g_fl_hb_next_ms = now + g_fl_hb_interval_ms;
        CVar fn = fl_event_resolve_cb(s, g_fl_hb_cb);
        if (fn.type_ == VAR_CLOSURE) {
            FakeluaCallClosureHost((State *) s, fn, 0, (const CVar *) 0);
        }
    }
}

void fl_register_lib_timer(FakeluaState *s) {
    CVar t = fl_table_new(s);
    fl_table_set_fn(s, t, "set", fl_timer_set);
    fl_table_set_fn(s, t, "del", fl_timer_del);
    fl_table_set_fn(s, t, "set_heartbeat", fl_timer_set_heartbeat);
    fl_table_set_fn(s, t, "register_obj_methods", fl_timer_register_obj_methods);
    flcc_set_global(s, "timer", t);
}
