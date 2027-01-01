// runtime module: runtime.tick
package main;

static CVar fl_runtime_tick(VarClosure *cl, CVar args) {
    (void) cl; (void) args;
    FakeluaState *s = g_active_state;
    fl_timer_tick_all(s);
    return flcc_nil();
}

void fl_register_lib_runtime(FakeluaState *s) {
    CVar t = fl_table_new(s);
    fl_table_set_fn(s, t, "tick", fl_runtime_tick);
    flcc_set_global(s, "runtime", t);
}
