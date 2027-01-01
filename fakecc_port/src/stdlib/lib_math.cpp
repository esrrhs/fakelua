// Lua 5.4 math standard library in FakeCC .cpp dialect.
package main;

// xoshiro256** PRNG state (matches Lua 5.4 math.random semantics)
static uint64_t g_rng_s0 = 0x9e3779b97f4a7c15ULL;
static uint64_t g_rng_s1 = 0xbf58476d1ce4e5b9ULL;
static uint64_t g_rng_s2 = 0x94d049bb133111ebULL;
static uint64_t g_rng_s3 = 0x369dea0f31a53f85ULL;

static uint64_t fl_rotl64(uint64_t x, int k) {
    return (x << k) | (x >> (64 - k));
}

static uint64_t fl_rng_next(void) {
    uint64_t res = fl_rotl64(g_rng_s1 * 5ULL, 7) * 9ULL;
    uint64_t t = g_rng_s1 << 17;
    g_rng_s2 ^= g_rng_s0;
    g_rng_s3 ^= g_rng_s1;
    g_rng_s1 ^= g_rng_s2;
    g_rng_s0 ^= g_rng_s3;
    g_rng_s2 ^= t;
    g_rng_s3 = fl_rotl64(g_rng_s3, 45);
    return res;
}

static void fl_rng_seed(uint64_t x, uint64_t y) {
    g_rng_s0 = x;
    g_rng_s1 = 0xffULL;
    g_rng_s2 = y;
    g_rng_s3 = 0ULL;
    for (int i = 0; i < 16; ++i) fl_rng_next();
}

static bool fl_m_try_str_num(FakeluaState *s, CVar v, bool *is_int, int64_t *out_i, double *out_f) {
    if (v.type_ != VAR_STRING || !cvar_s(v)) return false;
    const char *str = fl_arena_cstr(s, cvar_s(v)->data_, cvar_s(v)->size_);
    while (*str == ' ' || *str == '\t' || *str == '\n' || *str == '\r' || *str == '\f' || *str == '\v') str++;
    if (*str == 0) return false;
    char *end_i = (char *) 0;
    long long iv = strtoll(str, &end_i, 0);
    if (end_i && end_i != str) {
        const char *p = end_i;
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r' || *p == '\f' || *p == '\v') p++;
        if (*p == 0) {
            *is_int = true;
            *out_i = (int64_t) iv;
            *out_f = (double) iv;
            return true;
        }
    }
    char *end_f = (char *) 0;
    double fv = strtod(str, &end_f);
    if (end_f && end_f != str) {
        const char *p = end_f;
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r' || *p == '\f' || *p == '\v') p++;
        if (*p == 0) {
            *is_int = false;
            *out_i = 0;
            *out_f = fv;
            return true;
        }
    }
    return false;
}

static double fl_m_num(FakeluaState *s, CVar v, const char *fn) {
    if (v.type_ == VAR_INT) return (double) cvar_i(v);
    if (v.type_ == VAR_FLOAT) return cvar_f(v);
    bool is_i = false; int64_t iv = 0; double fv = 0.0;
    if (fl_m_try_str_num(s, v, &is_i, &iv, &fv)) return is_i ? (double) iv : fv;
    char msg[128];
    snprintf(msg, sizeof(msg), "bad argument to 'math.%s' (number expected)", fn);
    FakeluaThrowError((State *) s, msg);
    return 0.0;
}

static int64_t fl_m_int(FakeluaState *s, CVar v, const char *fn) {
    if (v.type_ == VAR_INT) return cvar_i(v);
    double d = 0.0;
    bool has_f = false;
    if (v.type_ == VAR_FLOAT) { d = cvar_f(v); has_f = true; }
    else {
        bool is_i = false; int64_t iv = 0; double fv = 0.0;
        if (fl_m_try_str_num(s, v, &is_i, &iv, &fv)) {
            if (is_i) return iv;
            d = fv; has_f = true;
        }
    }
    if (has_f) {
        double ip = 0.0;
        if (d == d && modf(d, &ip) == 0.0 && ip >= -9223372036854775808.0 && ip < 9223372036854775808.0) {
            return (int64_t) ip;
        }
    }
    char msg[128];
    snprintf(msg, sizeof(msg), "bad argument to 'math.%s' (number has no integer representation)", fn);
    FakeluaThrowError((State *) s, msg);
    return 0;
}

static bool fl_m_lt(FakeluaState *s, CVar a, CVar b) {
    if (a.type_ == VAR_INT && b.type_ == VAR_INT) return cvar_i(a) < cvar_i(b);
    if (a.type_ == VAR_INT && b.type_ == VAR_FLOAT) {
        int64_t i = cvar_i(a); double d = cvar_f(b);
        if (d != d) return false;
        if (d >= 9223372036854775808.0) return true;
        if (d < -9223372036854775808.0) return false;
        double fl = floor(d);
        int64_t di = (int64_t) fl;
        if (i < di) return true;
        if (i > di) return false;
        return d > fl;
    }
    if (a.type_ == VAR_FLOAT && b.type_ == VAR_INT) {
        double d = cvar_f(a); int64_t i = cvar_i(b);
        if (d != d) return false;
        if (d >= 9223372036854775808.0) return false;
        if (d < -9223372036854775808.0) return true;
        double fl = floor(d);
        int64_t di = (int64_t) fl;
        if (di < i) return true;
        if (di > i) return false;
        return false;
    }
    if (a.type_ == VAR_FLOAT && b.type_ == VAR_FLOAT) {
        return cvar_f(a) < cvar_f(b);
    }
    if (a.type_ == VAR_STRING && b.type_ == VAR_STRING && cvar_s(a) && cvar_s(b)) {
        VarString *sa = cvar_s(a);
        VarString *sb = cvar_s(b);
        int minl = sa->size_ < sb->size_ ? sa->size_ : sb->size_;
        int cmp = memcmp(sa->data_, sb->data_, (size_t) minl);
        if (cmp != 0) return cmp < 0;
        return sa->size_ < sb->size_;
    }
    CVar r = FakeluaMetaLt((State *) s, a, b);
    return fl_is_truthy(r);
}

static CVar fl_math_acos(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument #1 to 'math.acos'");
    return flcc_float(acos(fl_m_num(s, m->vars[0], "acos")));
}
static CVar fl_math_asin(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument #1 to 'math.asin'");
    return flcc_float(asin(fl_m_num(s, m->vars[0], "asin")));
}
static CVar fl_math_atan(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument #1 to 'math.atan'");
    double y = fl_m_num(s, m->vars[0], "atan");
    double x = (m->count >= 2 && m->vars[1].type_ != VAR_NIL) ? fl_m_num(s, m->vars[1], "atan") : 1.0;
    return flcc_float(atan2(y, x));
}
static CVar fl_math_cos(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument #1 to 'math.cos'");
    return flcc_float(cos(fl_m_num(s, m->vars[0], "cos")));
}
static CVar fl_math_sin(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument #1 to 'math.sin'");
    return flcc_float(sin(fl_m_num(s, m->vars[0], "sin")));
}
static CVar fl_math_tan(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument #1 to 'math.tan'");
    return flcc_float(tan(fl_m_num(s, m->vars[0], "tan")));
}
static CVar fl_math_deg(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument #1 to 'math.deg'");
    return flcc_float(fl_m_num(s, m->vars[0], "deg") * (180.0 / 3.14159265358979323846));
}
static CVar fl_math_rad(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument #1 to 'math.rad'");
    return flcc_float(fl_m_num(s, m->vars[0], "rad") * (3.14159265358979323846 / 180.0));
}
static CVar fl_math_exp(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument #1 to 'math.exp'");
    return flcc_float(exp(fl_m_num(s, m->vars[0], "exp")));
}
static CVar fl_math_log(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument #1 to 'math.log'");
    double x = fl_m_num(s, m->vars[0], "log");
    if (m->count >= 2 && m->vars[1].type_ != VAR_NIL) {
        double base = fl_m_num(s, m->vars[1], "log");
        if (base == 2.0) return flcc_float(log2(x));
        if (base == 10.0) return flcc_float(log10(x));
        return flcc_float(log(x) / log(base));
    }
    return flcc_float(log(x));
}
static CVar fl_math_fmod(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 2) FakeluaThrowError((State *) s, "bad argument to 'math.fmod'");
    if (m->vars[0].type_ == VAR_INT && m->vars[1].type_ == VAR_INT) {
        int64_t a = cvar_i(m->vars[0]);
        int64_t b = cvar_i(m->vars[1]);
        if (b == 0) FakeluaThrowError((State *) s, "bad argument #2 to 'math.fmod' (zero)");
        if (b == -1) return flcc_int(0);
        return flcc_int(a % b);
    }
    return flcc_float(fmod(fl_m_num(s, m->vars[0], "fmod"), fl_m_num(s, m->vars[1], "fmod")));
}
static CVar fl_math_modf(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument #1 to 'math.modf'");
    CVar res = FakeluaAllocMultiCVar((State *) s, 2);
    if (m->vars[0].type_ == VAR_INT) {
        cvar_m(res)->vars[0] = m->vars[0];
        cvar_m(res)->vars[1] = flcc_float(0.0);
        return res;
    }
    double x = fl_m_num(s, m->vars[0], "modf");
    double ip = 0.0;
    double fp = modf(x, &ip);
    if (ip == ip && ip >= -9223372036854775808.0 && ip < 9223372036854775808.0) {
        cvar_m(res)->vars[0] = flcc_int((int64_t) ip);
    } else {
        cvar_m(res)->vars[0] = flcc_float(ip);
    }
    cvar_m(res)->vars[1] = flcc_float(x == ip ? 0.0 : fp);
    return res;
}
static CVar fl_m_check_minmax_arg(FakeluaState *s, CVar v, const char *fn) {
    if (v.type_ == VAR_INT || v.type_ == VAR_FLOAT) return v;
    bool is_i = false; int64_t iv = 0; double fv = 0.0;
    if (fl_m_try_str_num(s, v, &is_i, &iv, &fv)) return is_i ? flcc_int(iv) : flcc_float(fv);
    char msg[128];
    snprintf(msg, sizeof(msg), "bad argument to 'math.%s' (number expected)", fn);
    FakeluaThrowError((State *) s, msg);
    return flcc_nil();
}

static CVar fl_math_max(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument #1 to 'math.max' (value expected)");
    CVar best = fl_m_check_minmax_arg(s, m->vars[0], "max");
    for (uint32_t i = 1; i < m->count; ++i) {
        CVar cur = fl_m_check_minmax_arg(s, m->vars[i], "max");
        if (fl_m_lt(s, best, cur)) best = cur;
    }
    return best;
}

static CVar fl_math_min(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument #1 to 'math.min' (value expected)");
    CVar best = fl_m_check_minmax_arg(s, m->vars[0], "min");
    for (uint32_t i = 1; i < m->count; ++i) {
        CVar cur = fl_m_check_minmax_arg(s, m->vars[i], "min");
        if (fl_m_lt(s, cur, best)) best = cur;
    }
    return best;
}

static CVar fl_math_tointeger(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument #1 to 'math.tointeger'");
    CVar v = m->vars[0];
    if (v.type_ == VAR_BOOL || v.type_ == VAR_TABLE || v.type_ == VAR_CLOSURE) {
        FakeluaThrowError((State *) s, "bad argument #1 to 'math.tointeger' (number expected)");
    }
    if (v.type_ == VAR_INT) return v;
    if (v.type_ == VAR_FLOAT) {
        double d = cvar_f(v);
        double ip = 0.0;
        if (d == d && modf(d, &ip) == 0.0 && ip >= -9223372036854775808.0 && ip < 9223372036854775808.0) {
            return flcc_int((int64_t) ip);
        }
    }
    if (v.type_ == VAR_STRING) {
        bool is_i = false; int64_t iv = 0; double fv = 0.0;
        if (fl_m_try_str_num(s, v, &is_i, &iv, &fv)) {
            if (is_i) return flcc_int(iv);
            double ip = 0.0;
            if (fv == fv && modf(fv, &ip) == 0.0 && ip >= -9223372036854775808.0 && ip < 9223372036854775808.0) {
                return flcc_int((int64_t) ip);
            }
        }
    }
    return flcc_nil();
}
static CVar fl_math_type(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument #1 to 'math.type'");
    if (m->vars[0].type_ == VAR_INT) return fl_make_cstr(s, "integer");
    if (m->vars[0].type_ == VAR_FLOAT) return fl_make_cstr(s, "float");
    return flcc_nil();
}
static CVar fl_math_ult(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 2) FakeluaThrowError((State *) s, "bad argument to 'math.ult'");
    uint64_t a = (uint64_t) fl_m_int(s, m->vars[0], "ult");
    uint64_t b = (uint64_t) fl_m_int(s, m->vars[1], "ult");
    return flcc_bool(a < b);
}
static CVar fl_math_random(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    int n = m ? (int) m->count : 0;
    uint64_t rv = fl_rng_next();
    if (n == 0) {
        double d = (double) (rv >> 11) * (1.0 / 9007199254740992.0);
        return flcc_float(d);
    }
    if (n == 1) {
        int64_t up = fl_m_int(s, m->vars[0], "random");
        if (up == 0) return flcc_int((int64_t) rv);
        if (up < 1) FakeluaThrowError((State *) s, "bad argument #1 to 'math.random' (interval is empty)");
        return flcc_int((int64_t) (rv % (uint64_t) up) + 1);
    }
    int64_t low = fl_m_int(s, m->vars[0], "random");
    int64_t up = fl_m_int(s, m->vars[1], "random");
    if (low > up) FakeluaThrowError((State *) s, "bad argument #1 to 'math.random' (interval is empty)");
    uint64_t span = (uint64_t) up - (uint64_t) low;
    if (span == 0xFFFFFFFFFFFFFFFFULL) return flcc_int((int64_t) rv);
    return flcc_int((int64_t) ((uint64_t) low + (rv % (span + 1ULL))));
}
static CVar fl_math_randomseed(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    int n = m ? (int) m->count : 0;
    uint64_t x = 0;
    uint64_t y = 0;
    if (n == 0) {
        x = (uint64_t) time((time_t *) 0);
        y = (uint64_t) clock() ^ ((uint64_t) getpid() << 16);
    } else if (n == 1) {
        x = (uint64_t) fl_m_int(s, m->vars[0], "randomseed");
        y = 0;
    } else {
        x = (uint64_t) fl_m_int(s, m->vars[0], "randomseed");
        y = (uint64_t) fl_m_int(s, m->vars[1], "randomseed");
    }
    fl_rng_seed(x, y);
    CVar res = FakeluaAllocMultiCVar((State *) s, 2);
    cvar_m(res)->vars[0] = flcc_int((int64_t) x);
    cvar_m(res)->vars[1] = flcc_int((int64_t) y);
    return res;
}

static CVar fl_math_abs2(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument #1 to 'math.abs' (number expected)");
    CVar v = m->vars[0];
    if (v.type_ == VAR_INT) { int64_t x = cvar_i(v); return flcc_int(x < 0 ? (int64_t)(-(uint64_t)x) : x); }
    if (v.type_ == VAR_FLOAT) return flcc_float(fabs(cvar_f(v)));
    bool is_i = false; int64_t iv = 0; double fv = 0.0;
    if (fl_m_try_str_num(s, v, &is_i, &iv, &fv)) {
        if (is_i) return flcc_int(iv < 0 ? (int64_t)(-(uint64_t)iv) : iv);
        return flcc_float(fabs(fv));
    }
    FakeluaThrowError((State *) s, "bad argument #1 to 'math.abs' (number expected)");
    return flcc_nil();
}
static CVar fl_math_floor2(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument #1 to 'math.floor' (number expected)");
    CVar v = m->vars[0];
    if (v.type_ == VAR_INT) return v;
    double d = floor(fl_m_num(s, v, "floor"));
    if (d == d && d >= -9223372036854775808.0 && d < 9223372036854775808.0) return flcc_int((int64_t) d);
    return flcc_float(d);
}
static CVar fl_math_ceil2(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument #1 to 'math.ceil' (number expected)");
    CVar v = m->vars[0];
    if (v.type_ == VAR_INT) return v;
    double d = ceil(fl_m_num(s, v, "ceil"));
    if (d == d && d >= -9223372036854775808.0 && d < 9223372036854775808.0) return flcc_int((int64_t) d);
    return flcc_float(d);
}
static CVar fl_math_sqrt2(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument #1 to 'math.sqrt' (number expected)");
    return flcc_float(sqrt(fl_m_num(s, m->vars[0], "sqrt")));
}
static CVar fl_math_pow(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 2) FakeluaThrowError((State *) s, "bad argument to 'math.pow'");
    return flcc_float(pow(fl_m_num(s, m->vars[0], "pow"), fl_m_num(s, m->vars[1], "pow")));
}
static CVar fl_math_atan2(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 2) FakeluaThrowError((State *) s, "bad argument to 'math.atan2'");
    return flcc_float(atan2(fl_m_num(s, m->vars[0], "atan2"), fl_m_num(s, m->vars[1], "atan2")));
}
static CVar fl_math_copysign(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 2) FakeluaThrowError((State *) s, "bad argument to 'math.copysign'");
    return flcc_float(copysign(fl_m_num(s, m->vars[0], "copysign"), fl_m_num(s, m->vars[1], "copysign")));
}
static CVar fl_math_log10(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument to 'math.log10'");
    return flcc_float(log10(fl_m_num(s, m->vars[0], "log10")));
}
static CVar fl_math_sinh(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument to 'math.sinh'");
    return flcc_float(sinh(fl_m_num(s, m->vars[0], "sinh")));
}
static CVar fl_math_cosh(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument to 'math.cosh'");
    return flcc_float(cosh(fl_m_num(s, m->vars[0], "cosh")));
}
static CVar fl_math_tanh(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument to 'math.tanh'");
    return flcc_float(tanh(fl_m_num(s, m->vars[0], "tanh")));
}
static CVar fl_math_ldexp(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 2) FakeluaThrowError((State *) s, "bad argument to 'math.ldexp'");
    double x = fl_m_num(s, m->vars[0], "ldexp");
    int64_t e = fl_m_int(s, m->vars[1], "ldexp");
    if (e > 2147483647LL) e = 2147483647LL;
    if (e < -2147483648LL) e = -2147483648LL;
    return flcc_float(ldexp(x, (int) e));
}
static CVar fl_math_frexp(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument to 'math.frexp'");
    int e = 0;
    double r = frexp(fl_m_num(s, m->vars[0], "frexp"), &e);
    CVar res = FakeluaAllocMultiCVar((State *) s, 2);
    cvar_m(res)->vars[0] = flcc_float(r);
    cvar_m(res)->vars[1] = flcc_int((int64_t) e);
    return res;
}
static CVar fl_math_erf(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument to 'math.erf'");
    return flcc_float(erf(fl_m_num(s, m->vars[0], "erf")));
}
static CVar fl_math_erfc(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument to 'math.erfc'");
    return flcc_float(erfc(fl_m_num(s, m->vars[0], "erfc")));
}
static CVar fl_math_gamma(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument to 'math.gamma'");
    return flcc_float(tgamma(fl_m_num(s, m->vars[0], "gamma")));
}
static CVar fl_math_lgamma(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument to 'math.lgamma'");
    return flcc_float(lgamma(fl_m_num(s, m->vars[0], "lgamma")));
}
static CVar fl_math_clamp(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 3) FakeluaThrowError((State *) s, "bad argument to 'math.clamp' (number expected)");
    CVar a = m->vars[0]; CVar lo = m->vars[1]; CVar hi = m->vars[2];
    if (a.type_ == VAR_INT && lo.type_ == VAR_INT && hi.type_ == VAR_INT) {
        int64_t x = cvar_i(a), l = cvar_i(lo), h = cvar_i(hi);
        if (l > h) FakeluaThrowError((State *) s, "bad argument to 'math.clamp' (min > max)");
        if (x < l) return flcc_int(l);
        if (x > h) return flcc_int(h);
        return flcc_int(x);
    }
    double x = fl_m_num(s, a, "clamp"), l = fl_m_num(s, lo, "clamp"), h = fl_m_num(s, hi, "clamp");
    if (l > h) FakeluaThrowError((State *) s, "bad argument to 'math.clamp' (min > max)");
    if (x != x) return flcc_float(x);
    if (x < l) return flcc_float(l);
    if (x > h) return flcc_float(h);
    return flcc_float(x);
}

void fl_register_lib_math(FakeluaState *s) {
    CVar t = flcc_get_global(s, "math");
    if (t.type_ != VAR_TABLE) t = fl_table_new(s);
    VarTable *mt = cvar_t(t);
    fl_table_rawset(s, mt, fl_make_cstr(s, "acos"), fl_make_native_closure(s, fl_math_acos));
    fl_table_rawset(s, mt, fl_make_cstr(s, "asin"), fl_make_native_closure(s, fl_math_asin));
    fl_table_rawset(s, mt, fl_make_cstr(s, "atan"), fl_make_native_closure(s, fl_math_atan));
    fl_table_rawset(s, mt, fl_make_cstr(s, "cos"), fl_make_native_closure(s, fl_math_cos));
    fl_table_rawset(s, mt, fl_make_cstr(s, "sin"), fl_make_native_closure(s, fl_math_sin));
    fl_table_rawset(s, mt, fl_make_cstr(s, "tan"), fl_make_native_closure(s, fl_math_tan));
    fl_table_rawset(s, mt, fl_make_cstr(s, "deg"), fl_make_native_closure(s, fl_math_deg));
    fl_table_rawset(s, mt, fl_make_cstr(s, "rad"), fl_make_native_closure(s, fl_math_rad));
    fl_table_rawset(s, mt, fl_make_cstr(s, "exp"), fl_make_native_closure(s, fl_math_exp));
    fl_table_rawset(s, mt, fl_make_cstr(s, "log"), fl_make_native_closure(s, fl_math_log));
    fl_table_rawset(s, mt, fl_make_cstr(s, "fmod"), fl_make_native_closure(s, fl_math_fmod));
    fl_table_rawset(s, mt, fl_make_cstr(s, "modf"), fl_make_native_closure(s, fl_math_modf));
    fl_table_rawset(s, mt, fl_make_cstr(s, "max"), fl_make_native_closure(s, fl_math_max));
    fl_table_rawset(s, mt, fl_make_cstr(s, "min"), fl_make_native_closure(s, fl_math_min));
    fl_table_rawset(s, mt, fl_make_cstr(s, "tointeger"), fl_make_native_closure(s, fl_math_tointeger));
    fl_table_rawset(s, mt, fl_make_cstr(s, "type"), fl_make_native_closure(s, fl_math_type));
    fl_table_rawset(s, mt, fl_make_cstr(s, "ult"), fl_make_native_closure(s, fl_math_ult));
    fl_table_rawset(s, mt, fl_make_cstr(s, "random"), fl_make_native_closure(s, fl_math_random));
    fl_table_rawset(s, mt, fl_make_cstr(s, "randomseed"), fl_make_native_closure(s, fl_math_randomseed));
    double huge_val = 1.0 / 0.0;
    fl_table_rawset(s, mt, fl_make_cstr(s, "abs"), fl_make_native_closure(s, fl_math_abs2));
    fl_table_rawset(s, mt, fl_make_cstr(s, "floor"), fl_make_native_closure(s, fl_math_floor2));
    fl_table_rawset(s, mt, fl_make_cstr(s, "ceil"), fl_make_native_closure(s, fl_math_ceil2));
    fl_table_rawset(s, mt, fl_make_cstr(s, "sqrt"), fl_make_native_closure(s, fl_math_sqrt2));
    fl_table_rawset(s, mt, fl_make_cstr(s, "pow"), fl_make_native_closure(s, fl_math_pow));
    fl_table_rawset(s, mt, fl_make_cstr(s, "atan2"), fl_make_native_closure(s, fl_math_atan2));
    fl_table_rawset(s, mt, fl_make_cstr(s, "copysign"), fl_make_native_closure(s, fl_math_copysign));
    fl_table_rawset(s, mt, fl_make_cstr(s, "log10"), fl_make_native_closure(s, fl_math_log10));
    fl_table_rawset(s, mt, fl_make_cstr(s, "sinh"), fl_make_native_closure(s, fl_math_sinh));
    fl_table_rawset(s, mt, fl_make_cstr(s, "cosh"), fl_make_native_closure(s, fl_math_cosh));
    fl_table_rawset(s, mt, fl_make_cstr(s, "tanh"), fl_make_native_closure(s, fl_math_tanh));
    fl_table_rawset(s, mt, fl_make_cstr(s, "ldexp"), fl_make_native_closure(s, fl_math_ldexp));
    fl_table_rawset(s, mt, fl_make_cstr(s, "frexp"), fl_make_native_closure(s, fl_math_frexp));
    fl_table_rawset(s, mt, fl_make_cstr(s, "erf"), fl_make_native_closure(s, fl_math_erf));
    fl_table_rawset(s, mt, fl_make_cstr(s, "erfc"), fl_make_native_closure(s, fl_math_erfc));
    fl_table_rawset(s, mt, fl_make_cstr(s, "gamma"), fl_make_native_closure(s, fl_math_gamma));
    fl_table_rawset(s, mt, fl_make_cstr(s, "lgamma"), fl_make_native_closure(s, fl_math_lgamma));
    fl_table_rawset(s, mt, fl_make_cstr(s, "clamp"), fl_make_native_closure(s, fl_math_clamp));
    fl_table_rawset(s, mt, fl_make_cstr(s, "huge"), flcc_float(huge_val));
    flcc_set_global(s, "math", t);
}
