// random module: exact PCG-32 + Splitmix64 parity with C++ libs/random/native_random.cpp
package main;

static uint64_t fl_rng_splitmix64(uint64_t *x) {
    *x = *x + 0x9e3779b97f4a7c15ULL;
    uint64_t z = *x;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
}

static uint32_t fl_rng_pcg_output(uint64_t state) {
    uint32_t xorshifted = (uint32_t) (((state >> 18) ^ state) >> 27);
    uint32_t rot = (uint32_t) (state >> 59);
    return (xorshifted >> rot) | (xorshifted << ((0u - rot) & 31u));
}

static uint64_t fl_rng_pcg_advance(uint64_t state) {
    return state * 6364136223846793005ULL + 1442695040888963407ULL;
}

static uint64_t fl_rng_get_state_u64(FakeluaState *s, CVar self) {
    if (self.type_ != VAR_TABLE || !cvar_t(self)) FakeluaThrowError((State *) s, "bad self to rng method");
    CVar closed = fl_table_get_cstr(s, self, "__closed");
    if (closed.type_ == VAR_BOOL && cvar_b(closed)) FakeluaThrowError((State *) s, "attempt to use a closed rng");
    CVar st = fl_table_get_cstr(s, self, "__state");
    return (uint64_t) cvar_i(st);
}

static void fl_rng_set_state_u64(FakeluaState *s, CVar self, uint64_t st) {
    fl_table_set_int(s, self, "__state", (int64_t) st);
}

static uint32_t fl_rng_next_u32(FakeluaState *s, CVar self) {
    uint64_t st = fl_rng_get_state_u64(s, self);
    uint32_t out = fl_rng_pcg_output(st);
    fl_rng_set_state_u64(s, self, fl_rng_pcg_advance(st));
    return out;
}

static double fl_rng_next_unit(FakeluaState *s, CVar self) {
    uint32_t hi = fl_rng_next_u32(s, self);
    uint32_t lo = fl_rng_next_u32(s, self);
    uint64_t val = (((uint64_t) hi) << 21) | (((uint64_t) lo) >> 11);
    return (double) val / (double) (1ULL << 53);
}

static CVar fl_rng_int(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    CVar self = flcc_arg(args, 0);
    if (flcc_argc(args) < 3) FakeluaThrowError((State *) s, "bad argument #1 to 'rng:int' (min and max expected)");
    int64_t lo = flcc_as_int(flcc_arg(args, 1));
    int64_t hi = flcc_as_int(flcc_arg(args, 2));
    if (lo > hi) FakeluaThrowError((State *) s, "bad argument #2 to 'rng:int' (max must be >= min)");
    if (lo == (-9223372036854775807LL - 1LL) && hi == 9223372036854775807LL) {
        uint32_t hi32 = fl_rng_next_u32(s, self);
        uint32_t lo32 = fl_rng_next_u32(s, self);
        return flcc_int((int64_t) ((((uint64_t) hi32) << 32) | (uint64_t) lo32));
    }
    uint64_t range = (uint64_t) hi - (uint64_t) lo + 1ULL;
    uint64_t umax = 18446744073709551615ULL;
    uint64_t threshold = (umax / range) * range;
    uint64_t r = 0;
    while (true) {
        uint32_t hi32 = fl_rng_next_u32(s, self);
        uint32_t lo32 = fl_rng_next_u32(s, self);
        r = (((uint64_t) hi32) << 32) | (uint64_t) lo32;
        if (r < threshold) break;
    }
    return flcc_int((int64_t) ((uint64_t) lo + (r % range)));
}

static CVar fl_rng_float(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    CVar self = flcc_arg(args, 0);
    if (flcc_argc(args) < 3) FakeluaThrowError((State *) s, "bad argument #1 to 'rng:float' (min and max expected)");
    double lo = flcc_as_float(flcc_arg(args, 1));
    double hi = flcc_as_float(flcc_arg(args, 2));
    if (lo >= hi) FakeluaThrowError((State *) s, "bad argument #2 to 'rng:float' (max must be > min)");
    return flcc_float(lo + fl_rng_next_unit(s, self) * (hi - lo));
}

static CVar fl_rng_dice(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    CVar self = flcc_arg(args, 0);
    if (flcc_argc(args) < 3) FakeluaThrowError((State *) s, "bad argument #1 to 'rng:dice'");
    int64_t count = flcc_as_int(flcc_arg(args, 1));
    int64_t sides = flcc_as_int(flcc_arg(args, 2));
    if (count <= 0 || sides <= 0 || count > 100000 || count > 9223372036854775807LL / sides) FakeluaThrowError((State *) s, "bad argument to 'rng:dice'");
    uint64_t range = (uint64_t) sides;
    uint64_t umax = 18446744073709551615ULL;
    uint64_t threshold = (umax / range) * range;
    int64_t sum = 0;
    for (int64_t i = 0; i < count; ++i) {
        uint64_t r = 0;
        while (true) {
            uint32_t hi32 = fl_rng_next_u32(s, self);
            uint32_t lo32 = fl_rng_next_u32(s, self);
            r = (((uint64_t) hi32) << 32) | (uint64_t) lo32;
            if (r < threshold) break;
        }
        sum += (int64_t) (r % range) + 1;
    }
    return flcc_int(sum);
}

static CVar fl_rng_chance(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    CVar self = flcc_arg(args, 0);
    double prob = flcc_as_float(flcc_arg(args, 1));
    if (prob <= 0.0) return flcc_bool(false);
    if (prob >= 1.0) return flcc_bool(true);
    return flcc_bool(fl_rng_next_unit(s, self) < prob);
}

static CVar fl_rng_weighted(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    CVar self = flcc_arg(args, 0);
    CVar tbl = flcc_arg(args, 1);
    if (tbl.type_ != VAR_TABLE || !cvar_t(tbl)) FakeluaThrowError((State *) s, "bad argument #1 to 'rng:weighted'");
    int64_t len = fl_table_rawlen(cvar_t(tbl));
    if (len <= 0) return flcc_nil();
    double *ws = (double *) malloc((size_t) len * sizeof(double));
    double total = 0.0;
    for (int64_t i = 1; i <= len; ++i) {
        CVar v = fl_table_rawget(cvar_t(tbl), flcc_int(i));
        double w = flcc_as_float(v);
        if (w < 0.0) w = 0.0;
        ws[i - 1] = w;
        total += w;
    }
    if (total <= 0.0) { free(ws); return flcc_nil(); }
    double r = fl_rng_next_unit(s, self) * total;
    double acc = 0.0;
    int64_t chosen = len;
    for (int64_t i = 0; i < len; ++i) {
        acc += ws[i];
        if (r < acc) { chosen = i + 1; break; }
    }
    free(ws);
    return flcc_int(chosen);
}

static CVar fl_rng_get_state(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    uint64_t st = fl_rng_get_state_u64(s, flcc_arg(args, 0));
    char buf[32];
    int n = snprintf(buf, sizeof(buf), "0x%016llX", (unsigned long long) st);
    return flcc_string(s, buf, n);
}

static CVar fl_rng_set_state(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    CVar self = flcc_arg(args, 0);
    fl_rng_get_state_u64(s, self);
    int len = 0;
    const char *hex = fl_check_str_arg(s, args, 1, "rng:set_state", &len);
    uint64_t st = (uint64_t) strtoull(hex, (char **) 0, 16);
    fl_rng_set_state_u64(s, self, st);
    return flcc_nil();
}

static CVar fl_rng_close(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    CVar self = flcc_arg(args, 0);
    if (self.type_ == VAR_TABLE && cvar_t(self)) {
        fl_table_rawset(s, cvar_t(self), fl_make_cstr(s, "__closed"), flcc_bool(true));
    }
    return flcc_nil();
}

static CVar fl_random_new(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    uint64_t seed = 0;
    if (flcc_argc(args) >= 1 && flcc_arg(args, 0).type_ != VAR_NIL) {
        seed = (uint64_t) flcc_as_int(flcc_arg(args, 0));
    } else {
        fl_timespec ts;
        clock_gettime(FL_CLOCK_MONOTONIC, &ts);
        seed = ((uint64_t) ts.tv_sec << 32) ^ (uint64_t) ts.tv_nsec ^ (uint64_t) getpid();
    }
    uint64_t x = seed;
    uint64_t init_state = fl_rng_splitmix64(&x);

    CVar obj = fl_table_new(s);
    fl_table_set_int(s, obj, "__state", (int64_t) init_state);
    fl_table_rawset(s, cvar_t(obj), fl_make_cstr(s, "__closed"), flcc_bool(false));
    fl_table_set_fn(s, obj, "int", fl_rng_int);
    fl_table_set_fn(s, obj, "float", fl_rng_float);
    fl_table_set_fn(s, obj, "dice", fl_rng_dice);
    fl_table_set_fn(s, obj, "chance", fl_rng_chance);
    fl_table_set_fn(s, obj, "weighted", fl_rng_weighted);
    fl_table_set_fn(s, obj, "get_state", fl_rng_get_state);
    fl_table_set_fn(s, obj, "set_state", fl_rng_set_state);
    fl_table_set_fn(s, obj, "close", fl_rng_close);
    return obj;
}

void fl_register_lib_random(FakeluaState *s) {
    CVar t = fl_table_new(s);
    fl_table_set_fn(s, t, "new", fl_random_new);
    flcc_set_global(s, "random", t);
}
