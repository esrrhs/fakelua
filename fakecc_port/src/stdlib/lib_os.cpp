// Lua 5.4 os standard library (+ fakelua os.sleep) in FakeCC .cpp dialect.
package main;
static VarString *fl_os_touch_vs(CVar v) { return cvar_s(v); }


static CVar fl_os_clock(VarClosure *cl, CVar args) {
    (void) cl; (void) args;
    // CLOCKS_PER_SEC is 1000000 on Linux glibc
    return flcc_float((double) clock() / 1000000.0);
}

static CVar fl_os_difftime(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 2) FakeluaThrowError((State *) s, "bad argument to 'os.difftime'");
    time_t t1 = (time_t) fl_m_num(s, m->vars[0], "os.difftime");
    time_t t0 = (time_t) fl_m_num(s, m->vars[1], "os.difftime");
    return flcc_float(difftime(t1, t0));
}

static CVar fl_os_getenv(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1 || (m->vars[0].type_ != VAR_STRING && m->vars[0].type_ != VAR_INT && m->vars[0].type_ != VAR_FLOAT)) {
        FakeluaThrowError((State *) s, "bad argument #1 to 'os.getenv' (string expected)");
    }
    const char *v = getenv(fl_cvar_cstr(s, m->vars[0], (int *) 0));
    if (!v) return flcc_nil();
    return fl_make_cstr(s, v);
}

static CVar fl_os_remove(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1 || m->vars[0].type_ != VAR_STRING || !cvar_s(m->vars[0])) {
        FakeluaThrowError((State *) s, "bad argument #1 to 'os.remove' (string expected)");
    }
    if (remove(fl_cvar_cstr(s, m->vars[0], (int *) 0)) == 0) return flcc_bool(true);
    CVar res = FakeluaAllocMultiCVar((State *) s, 2);
    cvar_m(res)->vars[0] = flcc_nil();
    cvar_m(res)->vars[1] = fl_make_cstr(s, "cannot remove file");
    return res;
}

static CVar fl_os_rename(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 2 || m->vars[0].type_ != VAR_STRING || m->vars[1].type_ != VAR_STRING) {
        FakeluaThrowError((State *) s, "bad argument to 'os.rename' (string expected)");
    }
    if (rename(fl_cvar_cstr(s, m->vars[0], (int *) 0), fl_cvar_cstr(s, m->vars[1], (int *) 0)) == 0) return flcc_bool(true);
    CVar res = FakeluaAllocMultiCVar((State *) s, 2);
    cvar_m(res)->vars[0] = flcc_nil();
    cvar_m(res)->vars[1] = fl_make_cstr(s, "cannot rename file");
    return res;
}

static CVar fl_os_tmpname(VarClosure *cl, CVar args) {
    (void) cl; (void) args; FakeluaState *s = g_active_state;
    char tmpl[64];
    strcpy(tmpl, "/tmp/flua_tmp_XXXXXX");
    int fd = mkstemp(tmpl);
    if (fd < 0) FakeluaThrowError((State *) s, "unable to generate a unique filename");
    close(fd);
    return fl_make_cstr(s, tmpl);
}

static CVar fl_os_execute(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count == 0 || m->vars[0].type_ == VAR_NIL) {
        bool avail = (system((const char *) 0) != 0);
        if (!m || m->count == 0) {
            CVar res = FakeluaAllocMultiCVar((State *) s, 3);
            cvar_m(res)->vars[0] = flcc_bool(avail);
            cvar_m(res)->vars[1] = fl_make_cstr(s, "exit");
            cvar_m(res)->vars[2] = flcc_int(0);
            return res;
        }
        return flcc_bool(avail);
    }
    if (m->vars[0].type_ != VAR_STRING || !cvar_s(m->vars[0])) {
        FakeluaThrowError((State *) s, "bad argument #1 to 'os.execute' (string expected)");
    }
    int st = system(fl_cvar_cstr(s, m->vars[0], (int *) 0));
    CVar res = FakeluaAllocMultiCVar((State *) s, 3);
    if (st == 0) {
        cvar_m(res)->vars[0] = flcc_bool(true);
        cvar_m(res)->vars[1] = fl_make_cstr(s, "exit");
        cvar_m(res)->vars[2] = flcc_int(0);
    } else {
        int code = (st >> 8) & 0xFF;
        cvar_m(res)->vars[0] = flcc_nil();
        cvar_m(res)->vars[1] = fl_make_cstr(s, "exit");
        cvar_m(res)->vars[2] = flcc_int((int64_t) code);
    }
    return res;
}

static CVar fl_os_exit(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    int code = 0;
    if (m && m->count >= 1 && m->vars[0].type_ != VAR_NIL) {
        if (m->vars[0].type_ == VAR_BOOL) code = cvar_b(m->vars[0]) ? 0 : 1;
        else if (m->vars[0].type_ == VAR_INT) code = (int) cvar_i(m->vars[0]);
        else FakeluaThrowError((State *) s, "bad argument #1 to 'os.exit' (boolean or integer expected)");
    }
    exit(code);
    return flcc_nil();
}

static int64_t fl_tm_get_field64(FakeluaState *s, VarTable *t, const char *key, int64_t def_val, bool req) {
    CVar v = fl_table_rawget(t, fl_make_cstr(s, key));
    if (v.type_ == VAR_NIL) {
        if (req) {
            char msg[128];
            snprintf(msg, sizeof(msg), "field '%s' missing in date table", key);
            FakeluaThrowError((State *) s, msg);
        }
        return def_val;
    }
    return fl_m_int(s, v, "os.time");
}

static CVar fl_os_time(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count == 0 || m->vars[0].type_ == VAR_NIL) {
        return flcc_int((int64_t) time((time_t *) 0));
    }
    if (m->vars[0].type_ != VAR_TABLE || !cvar_t(m->vars[0])) {
        FakeluaThrowError((State *) s, "bad argument #1 to 'os.time' (table expected)");
    }
    VarTable *t = cvar_t(m->vars[0]);
    fl_tm tm;
    memset(&tm, 0, sizeof(fl_tm));
    int64_t f_sec = fl_tm_get_field64(s, t, "sec", 0, false);
    int64_t f_min = fl_tm_get_field64(s, t, "min", 0, false);
    int64_t f_hour = fl_tm_get_field64(s, t, "hour", 12, false);
    int64_t f_day = fl_tm_get_field64(s, t, "day", 0, true);
    int64_t f_mon = fl_tm_get_field64(s, t, "month", 0, true);
    int64_t f_year = fl_tm_get_field64(s, t, "year", 0, true);
    if (f_year < -2000000000LL || f_year > 2000000000LL || f_mon < -2000000000LL || f_mon > 2000000000LL ||
        f_day < -2000000000LL || f_day > 2000000000LL || f_hour < -2000000000LL || f_hour > 2000000000LL ||
        f_min < -2000000000LL || f_min > 2000000000LL || f_sec < -2000000000LL || f_sec > 2000000000LL) {
        return flcc_nil();
    }
    tm.tm_sec = (int) f_sec;
    tm.tm_min = (int) f_min;
    tm.tm_hour = (int) f_hour;
    tm.tm_mday = (int) f_day;
    tm.tm_mon = (int) (f_mon - 1);
    tm.tm_year = (int) (f_year - 1900);
    CVar isdst = fl_table_rawget(t, fl_make_cstr(s, "isdst"));
    tm.tm_isdst = (isdst.type_ == VAR_NIL) ? -1 : (fl_is_truthy(isdst) ? 1 : 0);
    time_t res = mktime(&tm);
    if (res == (time_t) -1) return flcc_nil();
    return flcc_int((int64_t) res);
}

static CVar fl_os_date(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    const char *fmt = "%c";
    if (m && m->count >= 1 && m->vars[0].type_ != VAR_NIL) {
        if (m->vars[0].type_ != VAR_STRING && m->vars[0].type_ != VAR_INT && m->vars[0].type_ != VAR_FLOAT) {
            FakeluaThrowError((State *) s, "bad argument #1 to 'os.date' (string expected)");
        }
        fmt = fl_cvar_cstr(s, m->vars[0], (int *) 0);
    }
    time_t tval = (m && m->count >= 2 && m->vars[1].type_ != VAR_NIL)
                      ? (time_t) (m->vars[1].type_ == VAR_INT ? cvar_i(m->vars[1]) : (int64_t) cvar_f(m->vars[1]))
                      : time((time_t *) 0);
    fl_tm *stm = (fl_tm *) 0;
    if (fmt[0] == '!') {
        stm = gmtime(&tval);
        fmt++;
    } else {
        stm = localtime(&tval);
    }
    if (!stm) FakeluaThrowError((State *) s, "time result cannot be represented in this installation");
    if (strcmp(fmt, "*t") == 0) {
        CVar tbl = fl_table_new(s);
        VarTable *tt = cvar_t(tbl);
        fl_table_rawset(s, tt, fl_make_cstr(s, "year"), flcc_int((int64_t) stm->tm_year + 1900));
        fl_table_rawset(s, tt, fl_make_cstr(s, "month"), flcc_int((int64_t) stm->tm_mon + 1));
        fl_table_rawset(s, tt, fl_make_cstr(s, "day"), flcc_int((int64_t) stm->tm_mday));
        fl_table_rawset(s, tt, fl_make_cstr(s, "hour"), flcc_int((int64_t) stm->tm_hour));
        fl_table_rawset(s, tt, fl_make_cstr(s, "min"), flcc_int((int64_t) stm->tm_min));
        fl_table_rawset(s, tt, fl_make_cstr(s, "sec"), flcc_int((int64_t) stm->tm_sec));
        fl_table_rawset(s, tt, fl_make_cstr(s, "wday"), flcc_int((int64_t) stm->tm_wday + 1));
        fl_table_rawset(s, tt, fl_make_cstr(s, "yday"), flcc_int((int64_t) stm->tm_yday + 1));
        fl_table_rawset(s, tt, fl_make_cstr(s, "isdst"), flcc_bool(stm->tm_isdst > 0));
        return tbl;
    }
    if (fmt[0] == 0) return flcc_string(s, "", 0);
    for (const char *fp = fmt; *fp; ++fp) {
        if (*fp == '%') {
            fp++;
            if (*fp == 0) FakeluaThrowError((State *) s, "invalid conversion specifier in 'os.date'");
            if (*fp == 'E' || *fp == 'O') {
                fp++;
                if (*fp == 0) FakeluaThrowError((State *) s, "invalid conversion specifier in 'os.date'");
            }
            const char *ok_specs = "aAbBcCdDeFgGhHIjklmMnOpPrRsStTuUVwWxXyYzZ%+";
            bool found = false;
            for (const char *op = ok_specs; *op; ++op) { if (*op == *fp) { found = true; break; } }
            if (!found) FakeluaThrowError((State *) s, "invalid conversion specifier in 'os.date'");
        }
    }
    char buf[512];
    size_t n = strftime(buf, sizeof(buf), fmt, stm);
    return flcc_string(s, buf, (int) n);
}

static CVar fl_os_sleep(VarClosure *cl, CVar args) {
    (void) cl; VarMulti *m = cvar_m(args);
    if (m && m->count >= 1) {
        int64_t ms = m->vars[0].type_ == VAR_INT ? cvar_i(m->vars[0]) : (int64_t) cvar_f(m->vars[0]);
        if (ms > 0) usleep((unsigned int) (ms * 1000));
    }
    return flcc_nil();
}

static CVar fl_os_setlocale(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    const char *loc = (const char *) 0;
    if (m && m->count >= 1 && m->vars[0].type_ != VAR_NIL) {
        if (m->vars[0].type_ != VAR_STRING || !cvar_s(m->vars[0])) {
            FakeluaThrowError((State *) s, "bad argument #1 to 'os.setlocale' (string expected)");
        }
        loc = fl_cvar_cstr(s, m->vars[0], (int *) 0);
    }
    int cat = 6; // LC_ALL=6 on Linux glibc
    if (m && m->count >= 2 && m->vars[1].type_ != VAR_NIL) {
        const char *cs = fl_cvar_cstr(s, m->vars[1], (int *) 0);
        if (strcmp(cs, "all") == 0) cat = 6;
        else if (strcmp(cs, "collate") == 0) cat = 3;
        else if (strcmp(cs, "ctype") == 0) cat = 0;
        else if (strcmp(cs, "monetary") == 0) cat = 4;
        else if (strcmp(cs, "numeric") == 0) cat = 1;
        else if (strcmp(cs, "time") == 0) cat = 2;
        else FakeluaThrowError((State *) s, "invalid category in 'os.setlocale'");
    }
    char *res = setlocale(cat, loc);
    if (!res) return flcc_nil();
    return fl_make_cstr(s, res);
}

void fl_register_lib_os(FakeluaState *s) {
    CVar t = fl_table_new(s);
    VarTable *ot = cvar_t(t);
    fl_table_rawset(s, ot, fl_make_cstr(s, "clock"), fl_make_native_closure(s, fl_os_clock));
    fl_table_rawset(s, ot, fl_make_cstr(s, "date"), fl_make_native_closure(s, fl_os_date));
    fl_table_rawset(s, ot, fl_make_cstr(s, "difftime"), fl_make_native_closure(s, fl_os_difftime));
    fl_table_rawset(s, ot, fl_make_cstr(s, "execute"), fl_make_native_closure(s, fl_os_execute));
    fl_table_rawset(s, ot, fl_make_cstr(s, "exit"), fl_make_native_closure(s, fl_os_exit));
    fl_table_rawset(s, ot, fl_make_cstr(s, "getenv"), fl_make_native_closure(s, fl_os_getenv));
    fl_table_rawset(s, ot, fl_make_cstr(s, "remove"), fl_make_native_closure(s, fl_os_remove));
    fl_table_rawset(s, ot, fl_make_cstr(s, "rename"), fl_make_native_closure(s, fl_os_rename));
    fl_table_rawset(s, ot, fl_make_cstr(s, "time"), fl_make_native_closure(s, fl_os_time));
    fl_table_rawset(s, ot, fl_make_cstr(s, "tmpname"), fl_make_native_closure(s, fl_os_tmpname));
    fl_table_rawset(s, ot, fl_make_cstr(s, "sleep"), fl_make_native_closure(s, fl_os_sleep));
    fl_table_rawset(s, ot, fl_make_cstr(s, "setlocale"), fl_make_native_closure(s, fl_os_setlocale));
    flcc_set_global(s, "os", t);
}
