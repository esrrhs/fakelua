// container module: deque, vector, small_vector, list, map, set
package main;

const int FL_CNT_SEQ = 0;
const int FL_CNT_MAP = 1;
const int FL_CNT_SET = 2;

typedef struct FlContainer {
    int kind;
    bool closed;
    // For SEQ: dynamic array of CVar
    CVar *items;
    int len;
    int cap;
    // For MAP/SET: key-value pairs
    CVar *keys;
    CVar *vals;
} FlContainer;

static FlContainer *fl_cnt_get(FakeluaState *s, CVar self) {
    if (self.type_ != VAR_TABLE || !cvar_t(self)) FakeluaThrowError((State *) s, "bad self to container method");
    CVar ptr = fl_table_get_cstr(s, self, "__ptr");
    if (ptr.type_ != VAR_INT || cvar_i(ptr) == 0) FakeluaThrowError((State *) s, "container is closed");
    FlContainer *c = (FlContainer *) (uintptr_t) cvar_i(ptr);
    if (c->closed) FakeluaThrowError((State *) s, "container is closed");
    return c;
}

static void fl_cnt_ensure(FlContainer *c, int need) {
    if (need <= c->cap) return;
    int nc = c->cap ? c->cap * 2 : 16;
    while (nc < need) nc *= 2;
    if (c->kind == FL_CNT_SEQ) {
        c->items = (CVar *) realloc(c->items, (size_t) nc * sizeof(CVar));
    } else {
        c->keys = (CVar *) realloc(c->keys, (size_t) nc * sizeof(CVar));
        c->vals = (CVar *) realloc(c->vals, (size_t) nc * sizeof(CVar));
    }
    c->cap = nc;
}

static CVar fl_cnt_push_back(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    FlContainer *c = fl_cnt_get(s, flcc_arg(args, 0));
    fl_cnt_ensure(c, c->len + 1);
    c->items[c->len++] = flcc_arg(args, 1);
    return flcc_nil();
}

static CVar fl_cnt_push_front(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    FlContainer *c = fl_cnt_get(s, flcc_arg(args, 0));
    fl_cnt_ensure(c, c->len + 1);
    if (c->len > 0) memmove(&c->items[1], &c->items[0], (size_t) c->len * sizeof(CVar));
    c->items[0] = flcc_arg(args, 1);
    c->len++;
    return flcc_nil();
}

static CVar fl_cnt_pop_back(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    FlContainer *c = fl_cnt_get(s, flcc_arg(args, 0));
    if (c->len == 0) return flcc_nil();
    return c->items[--c->len];
}

static CVar fl_cnt_pop_front(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    FlContainer *c = fl_cnt_get(s, flcc_arg(args, 0));
    if (c->len == 0) return flcc_nil();
    CVar v = c->items[0];
    c->len--;
    if (c->len > 0) memmove(&c->items[0], &c->items[1], (size_t) c->len * sizeof(CVar));
    return v;
}

static CVar fl_cnt_front(VarClosure *cl, CVar args) {
    (void) cl;
    FlContainer *c = fl_cnt_get(g_active_state, flcc_arg(args, 0));
    return c->len > 0 ? c->items[0] : flcc_nil();
}

static CVar fl_cnt_back(VarClosure *cl, CVar args) {
    (void) cl;
    FlContainer *c = fl_cnt_get(g_active_state, flcc_arg(args, 0));
    return c->len > 0 ? c->items[c->len - 1] : flcc_nil();
}

static CVar fl_cnt_at(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    FlContainer *c = fl_cnt_get(s, flcc_arg(args, 0));
    int64_t idx = flcc_as_int(flcc_arg(args, 1));
    if (idx < 1 || idx > c->len) return flcc_nil();
    return c->items[idx - 1];
}

static CVar fl_cnt_seq_set(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    FlContainer *c = fl_cnt_get(s, flcc_arg(args, 0));
    int64_t idx = flcc_as_int(flcc_arg(args, 1));
    if (idx < 1 || idx > c->len) FakeluaThrowError((State *) s, "container:set index out of range");
    c->items[idx - 1] = flcc_arg(args, 2);
    return flcc_nil();
}

static CVar fl_cnt_size(VarClosure *cl, CVar args) {
    (void) cl;
    FlContainer *c = fl_cnt_get(g_active_state, flcc_arg(args, 0));
    return flcc_int(c->len);
}

static CVar fl_cnt_empty(VarClosure *cl, CVar args) {
    (void) cl;
    FlContainer *c = fl_cnt_get(g_active_state, flcc_arg(args, 0));
    return flcc_bool(c->len == 0);
}

static CVar fl_cnt_clear(VarClosure *cl, CVar args) {
    (void) cl;
    FlContainer *c = fl_cnt_get(g_active_state, flcc_arg(args, 0));
    c->len = 0;
    return flcc_nil();
}

static CVar fl_cnt_close(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    CVar self = flcc_arg(args, 0);
    if (self.type_ == VAR_TABLE && cvar_t(self)) {
        CVar ptr = fl_table_get_cstr(s, self, "__ptr");
        if (ptr.type_ == VAR_INT && cvar_i(ptr) != 0) {
            FlContainer *c = (FlContainer *) (uintptr_t) cvar_i(ptr);
            if (c->items) free(c->items);
            if (c->keys) free(c->keys);
            if (c->vals) free(c->vals);
            free(c);
            fl_table_set_int(s, self, "__ptr", 0);
        }
    }
    return flcc_nil();
}

static CVar fl_cnt_to_table(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    FlContainer *c = fl_cnt_get(s, flcc_arg(args, 0));
    CVar tbl = fl_table_new(s);
    if (c->kind == FL_CNT_SEQ) {
        for (int i = 0; i < c->len; ++i) fl_table_rawset(s, cvar_t(tbl), flcc_int(i + 1), c->items[i]);
    } else if (c->kind == FL_CNT_MAP) {
        for (int i = 0; i < c->len; ++i) fl_table_rawset(s, cvar_t(tbl), c->keys[i], c->vals[i]);
    } else {
        for (int i = 0; i < c->len; ++i) fl_table_rawset(s, cvar_t(tbl), flcc_int(i + 1), c->keys[i]);
    }
    return tbl;
}

static void fl_cnt_check_scalar_key(FakeluaState *s, CVar k) {
    if (k.type_ == VAR_TABLE || k.type_ == VAR_CLOSURE) {
        FakeluaThrowError((State *) s, "container key must be scalar");
    }
}

static int fl_cnt_key_rank(CVar k) {
    if (k.type_ == VAR_NIL) return 0;
    if (k.type_ == VAR_BOOL) return 1;
    if (k.type_ == VAR_INT) return 2;
    if (k.type_ == VAR_FLOAT) {
        double d = cvar_f(k);
        return (d != d) ? 3 : 2;
    }
    if (k.type_ == VAR_STRING) return 4;
    return 5;
}

static int fl_cnt_key_cmp(CVar a, CVar b) {
    int ra = fl_cnt_key_rank(a);
    int rb = fl_cnt_key_rank(b);
    if (ra != rb) return ra < rb ? -1 : 1;
    if (ra == 0 || ra == 3) return 0;
    if (ra == 1) {
        int ba = cvar_b(a) ? 1 : 0;
        int bb = cvar_b(b) ? 1 : 0;
        return ba < bb ? -1 : (ba > bb ? 1 : 0);
    }
    if (ra == 2) {
        if (a.type_ == VAR_INT && b.type_ == VAR_INT) {
            int64_t ia = cvar_i(a), ib = cvar_i(b);
            return ia < ib ? -1 : (ia > ib ? 1 : 0);
        }
        double da = a.type_ == VAR_INT ? (double) cvar_i(a) : cvar_f(a);
        double db = b.type_ == VAR_INT ? (double) cvar_i(b) : cvar_f(b);
        return da < db ? -1 : (da > db ? 1 : 0);
    }
    if (ra == 4) {
        VarString *sa = cvar_s(a), *sb = cvar_s(b);
        if (!sa && !sb) return 0;
        if (!sa) return -1;
        if (!sb) return 1;
        uint32_t mn = sa->size_ < sb->size_ ? sa->size_ : sb->size_;
        int r = memcmp(sa->data_, sb->data_, mn);
        if (r != 0) return r < 0 ? -1 : 1;
        return sa->size_ < sb->size_ ? -1 : (sa->size_ > sb->size_ ? 1 : 0);
    }
    return fl_cvar_equal(a, b) ? 0 : -1;
}

static int fl_cnt_find_key(FlContainer *c, CVar k) {
    for (int i = 0; i < c->len; ++i) {
        if (fl_cnt_key_cmp(c->keys[i], k) == 0) return i;
    }
    return -1;
}

static void fl_cnt_insert_sorted(FlContainer *c, CVar k, CVar v) {
    fl_cnt_ensure(c, c->len + 1);
    int pos = c->len;
    while (pos > 0 && fl_cnt_key_cmp(k, c->keys[pos - 1]) < 0) {
        c->keys[pos] = c->keys[pos - 1];
        c->vals[pos] = c->vals[pos - 1];
        pos--;
    }
    c->keys[pos] = k;
    c->vals[pos] = v;
    c->len++;
}

static CVar fl_cnt_map_set(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    FlContainer *c = fl_cnt_get(s, flcc_arg(args, 0));
    CVar k = flcc_arg(args, 1);
    CVar v = flcc_arg(args, 2);
    fl_cnt_check_scalar_key(s, k);
    int idx = fl_cnt_find_key(c, k);
    if (idx >= 0) { c->vals[idx] = v; return flcc_nil(); }
    fl_cnt_insert_sorted(c, k, v);
    return flcc_nil();
}

static CVar fl_cnt_map_get(VarClosure *cl, CVar args) {
    (void) cl;
    FlContainer *c = fl_cnt_get(g_active_state, flcc_arg(args, 0));
    int idx = fl_cnt_find_key(c, flcc_arg(args, 1));
    return idx >= 0 ? c->vals[idx] : flcc_nil();
}

static CVar fl_cnt_has(VarClosure *cl, CVar args) {
    (void) cl;
    FlContainer *c = fl_cnt_get(g_active_state, flcc_arg(args, 0));
    return flcc_bool(fl_cnt_find_key(c, flcc_arg(args, 1)) >= 0);
}

static CVar fl_cnt_erase(VarClosure *cl, CVar args) {
    (void) cl;
    FlContainer *c = fl_cnt_get(g_active_state, flcc_arg(args, 0));
    int idx = fl_cnt_find_key(c, flcc_arg(args, 1));
    if (idx < 0) return flcc_bool(false);
    c->len--;
    if (idx < c->len) {
        memmove(&c->keys[idx], &c->keys[idx + 1], (size_t) (c->len - idx) * sizeof(CVar));
        memmove(&c->vals[idx], &c->vals[idx + 1], (size_t) (c->len - idx) * sizeof(CVar));
    }
    return flcc_bool(true);
}

static CVar fl_cnt_keys_or_vals(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    FlContainer *c = fl_cnt_get(s, flcc_arg(args, 0));
    CVar tbl = fl_table_new(s);
    for (int i = 0; i < c->len; ++i) fl_table_rawset(s, cvar_t(tbl), flcc_int(i + 1), c->keys[i]);
    return tbl;
}

static CVar fl_cnt_set_insert(VarClosure *cl, CVar args) {
    (void) cl;
    FlContainer *c = fl_cnt_get(g_active_state, flcc_arg(args, 0));
    CVar v = flcc_arg(args, 1);
    if (fl_cnt_find_key(c, v) >= 0) return flcc_bool(false);
    fl_cnt_ensure(c, c->len + 1);
    c->keys[c->len] = v;
    c->vals[c->len] = flcc_bool(true);
    c->len++;
    return flcc_bool(true);
}

static CVar fl_cnt_new_seq(FakeluaState *s) {
    FlContainer *c = (FlContainer *) calloc(1, sizeof(FlContainer));
    c->kind = FL_CNT_SEQ;
    CVar obj = fl_table_new(s);
    fl_table_set_int(s, obj, "__ptr", (int64_t) (uintptr_t) c);
    fl_table_set_fn(s, obj, "push_back", fl_cnt_push_back);
    fl_table_set_fn(s, obj, "push_front", fl_cnt_push_front);
    fl_table_set_fn(s, obj, "pop_back", fl_cnt_pop_back);
    fl_table_set_fn(s, obj, "pop_front", fl_cnt_pop_front);
    fl_table_set_fn(s, obj, "front", fl_cnt_front);
    fl_table_set_fn(s, obj, "back", fl_cnt_back);
    fl_table_set_fn(s, obj, "at", fl_cnt_at);
    fl_table_set_fn(s, obj, "set", fl_cnt_seq_set);
    fl_table_set_fn(s, obj, "size", fl_cnt_size);
    fl_table_set_fn(s, obj, "empty", fl_cnt_empty);
    fl_table_set_fn(s, obj, "clear", fl_cnt_clear);
    fl_table_set_fn(s, obj, "to_table", fl_cnt_to_table);
    fl_table_set_fn(s, obj, "close", fl_cnt_close);
    return obj;
}

static CVar fl_container_seq(VarClosure *cl, CVar args) { (void) cl; (void) args; return fl_cnt_new_seq(g_active_state); }

static CVar fl_container_map(VarClosure *cl, CVar args) {
    (void) cl; (void) args;
    FakeluaState *s = g_active_state;
    FlContainer *c = (FlContainer *) calloc(1, sizeof(FlContainer));
    c->kind = FL_CNT_MAP;
    CVar obj = fl_table_new(s);
    fl_table_set_int(s, obj, "__ptr", (int64_t) (uintptr_t) c);
    fl_table_set_fn(s, obj, "set", fl_cnt_map_set);
    fl_table_set_fn(s, obj, "get", fl_cnt_map_get);
    fl_table_set_fn(s, obj, "has", fl_cnt_has);
    fl_table_set_fn(s, obj, "erase", fl_cnt_erase);
    fl_table_set_fn(s, obj, "keys", fl_cnt_keys_or_vals);
    fl_table_set_fn(s, obj, "size", fl_cnt_size);
    fl_table_set_fn(s, obj, "empty", fl_cnt_empty);
    fl_table_set_fn(s, obj, "clear", fl_cnt_clear);
    fl_table_set_fn(s, obj, "to_table", fl_cnt_to_table);
    fl_table_set_fn(s, obj, "close", fl_cnt_close);
    return obj;
}

static CVar fl_container_set(VarClosure *cl, CVar args) {
    (void) cl; (void) args;
    FakeluaState *s = g_active_state;
    FlContainer *c = (FlContainer *) calloc(1, sizeof(FlContainer));
    c->kind = FL_CNT_SET;
    CVar obj = fl_table_new(s);
    fl_table_set_int(s, obj, "__ptr", (int64_t) (uintptr_t) c);
    fl_table_set_fn(s, obj, "insert", fl_cnt_set_insert);
    fl_table_set_fn(s, obj, "has", fl_cnt_has);
    fl_table_set_fn(s, obj, "erase", fl_cnt_erase);
    fl_table_set_fn(s, obj, "values", fl_cnt_keys_or_vals);
    fl_table_set_fn(s, obj, "size", fl_cnt_size);
    fl_table_set_fn(s, obj, "empty", fl_cnt_empty);
    fl_table_set_fn(s, obj, "clear", fl_cnt_clear);
    fl_table_set_fn(s, obj, "to_table", fl_cnt_to_table);
    fl_table_set_fn(s, obj, "close", fl_cnt_close);
    return obj;
}

void fl_register_lib_container(FakeluaState *s) {
    CVar t = fl_table_new(s);
    fl_table_set_fn(s, t, "deque", fl_container_seq);
    fl_table_set_fn(s, t, "vector", fl_container_seq);
    fl_table_set_fn(s, t, "small_vector", fl_container_seq);
    fl_table_set_fn(s, t, "list", fl_container_seq);
    fl_table_set_fn(s, t, "map", fl_container_map);
    fl_table_set_fn(s, t, "set", fl_container_set);
    flcc_set_global(s, "container", t);
}
