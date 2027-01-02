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

static bool fl_os_stat_raw(const char *path, uint32_t *out_mode, int64_t *out_size, int64_t *out_mtime) {
    unsigned char sb[160];
    memset(sb, 0, sizeof(sb));
    if (stat(path, (void *) sb) != 0) return false;
    uint32_t mode = 0;
    int64_t sz = 0;
    int64_t mt = 0;
    memcpy(&mode, sb + 24, 4);
    memcpy(&sz, sb + 48, 8);
    memcpy(&mt, sb + 88, 8);
    if (out_mode) *out_mode = mode;
    if (out_size) *out_size = sz;
    if (out_mtime) *out_mtime = mt;
    return true;
}
static const char *fl_os_check_path(FakeluaState *s, VarMulti *m, int idx, const char *fn) {
    if (!m || m->count <= (uint32_t) idx || m->vars[idx].type_ != VAR_STRING || !cvar_s(m->vars[idx])) {
        char msg[128];
        snprintf(msg, sizeof(msg), "bad argument #%d to 'os.%s' (string expected)", idx + 1, fn);
        FakeluaThrowError((State *) s, msg);
    }
    return fl_cvar_cstr(s, m->vars[idx], (int *) 0);
}
static CVar fl_os_exists(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    return flcc_bool(fl_os_stat_raw(fl_os_check_path(s, m, 0, "exists"), (uint32_t *) 0, (int64_t *) 0, (int64_t *) 0));
}
static CVar fl_os_isfile(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    uint32_t mode = 0;
    if (!fl_os_stat_raw(fl_os_check_path(s, m, 0, "isfile"), &mode, (int64_t *) 0, (int64_t *) 0)) return flcc_bool(false);
    return flcc_bool((mode & 0170000u) == 0100000u);
}
static CVar fl_os_isdir(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    uint32_t mode = 0;
    if (!fl_os_stat_raw(fl_os_check_path(s, m, 0, "isdir"), &mode, (int64_t *) 0, (int64_t *) 0)) return flcc_bool(false);
    return flcc_bool((mode & 0170000u) == 0040000u);
}
static CVar fl_os_filesize(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    uint32_t mode = 0; int64_t sz = 0;
    if (!fl_os_stat_raw(fl_os_check_path(s, m, 0, "filesize"), &mode, &sz, (int64_t *) 0)) return flcc_nil();
    return flcc_int(sz);
}
static CVar fl_os_mtime(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    uint32_t mode = 0; int64_t mt = 0;
    if (!fl_os_stat_raw(fl_os_check_path(s, m, 0, "mtime"), &mode, (int64_t *) 0, &mt)) return flcc_nil();
    return flcc_int(mt);
}
static CVar fl_os_basename(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    const char *p = fl_os_check_path(s, m, 0, "basename");
    int len = (int) strlen(p);
    while (len > 1 && p[len - 1] == '/') len--;
    int i = len - 1;
    while (i >= 0 && p[i] != '/') i--;
    return flcc_string(s, p + i + 1, len - (i + 1));
}
static CVar fl_os_dirname(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    const char *p = fl_os_check_path(s, m, 0, "dirname");
    int len = (int) strlen(p);
    while (len > 1 && p[len - 1] == '/') len--;
    int i = len - 1;
    while (i >= 0 && p[i] != '/') i--;
    if (i < 0) return fl_make_cstr(s, "");
    if (i == 0) return fl_make_cstr(s, "/");
    return flcc_string(s, p, i);
}
static CVar fl_os_extension(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    const char *p = fl_os_check_path(s, m, 0, "extension");
    int len = (int) strlen(p);
    int slash = len - 1;
    while (slash >= 0 && p[slash] != '/') slash--;
    int dot = len - 1;
    while (dot > slash + 1 && p[dot] != '.') dot--;
    if (dot <= slash + 1 || p[dot] != '.') return fl_make_cstr(s, "");
    return flcc_string(s, p + dot, len - dot);
}
static CVar fl_os_join(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    StrBuf sb;
    sb.init();
    if (m) {
        for (uint32_t i = 0; i < m->count; ++i) {
            const char *part = fl_os_check_path(s, m, (int) i, "join");
            size_t plen = strlen(part);
            if (plen == 0) continue;
            if (part[0] == '/') { sb.len = 0; }
            else if (sb.len > 0 && sb.data[sb.len - 1] != '/') sb.push_char('/');
            sb.append_n(part, plen);
        }
    }
    CVar res = flcc_string(s, sb.data, (int) sb.len);
    sb.destroy();
    return res;
}
static CVar fl_os_absolute(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    const char *p = fl_os_check_path(s, m, 0, "absolute");
    if (p[0] == '/') return fl_make_cstr(s, p);
    char cwd[4096];
    if (!getcwd(cwd, sizeof(cwd))) return fl_make_cstr(s, p);
    StrBuf sb;
    sb.init();
    sb.append(cwd);
    if (sb.len > 0 && sb.data[sb.len - 1] != '/') sb.push_char('/');
    sb.append(p);
    CVar res = flcc_string(s, sb.data, (int) sb.len);
    sb.destroy();
    return res;
}
static CVar fl_os_canonical(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    const char *p = fl_os_check_path(s, m, 0, "canonical");
    char out[4096];
    char *r = realpath(p, out);
    if (!r) return flcc_nil();
    return fl_make_cstr(s, r);
}
static CVar fl_os_mkdir(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    const char *p = fl_os_check_path(s, m, 0, "mkdir");
    char buf[4096];
    size_t len = strlen(p);
    if (len == 0 || len >= sizeof(buf)) return flcc_bool(false);
    memcpy(buf, p, len + 1);
    for (size_t i = 1; i <= len; ++i) {
        if (buf[i] == '/' || buf[i] == 0) {
            char saved = buf[i];
            buf[i] = 0;
            uint32_t mode = 0;
            if (!fl_os_stat_raw(buf, &mode, (int64_t *) 0, (int64_t *) 0)) {
                if (mkdir(buf, 0755u) != 0) return flcc_bool(false);
            }
            buf[i] = saved;
        }
    }
    return flcc_bool(true);
}
static CVar fl_os_listdir(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    const char *p = fl_os_check_path(s, m, 0, "listdir");
    void *dp = opendir(p);
    if (!dp) return flcc_nil();
    CVar tbl = fl_table_new(s);
    VarTable *t = cvar_t(tbl);
    int64_t idx = 1;
    while (1) {
        void *ent = readdir(dp);
        if (!ent) break;
        const char *name = (const char *) ent + 19;
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) continue;
        fl_table_rawset(s, t, flcc_int(idx++), fl_make_cstr(s, name));
    }
    closedir(dp);
    return tbl;
}
static CVar fl_os_copy(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    const char *src = fl_os_check_path(s, m, 0, "copy");
    const char *dst = fl_os_check_path(s, m, 1, "copy");
    FILE *in = fopen(src, "rb");
    if (!in) return flcc_bool(false);
    FILE *out = fopen(dst, "wb");
    if (!out) { fclose(in); return flcc_bool(false); }
    char buf[4096];
    while (1) {
        size_t n = fread(buf, 1, sizeof(buf), in);
        if (n > 0) fwrite(buf, 1, n, out);
        if (n < sizeof(buf)) break;
    }
    fclose(in);
    fclose(out);
    return flcc_bool(true);
}
static CVar fl_os_getcwd(VarClosure *cl, CVar args) {
    (void) cl; (void) args; FakeluaState *s = g_active_state;
    char buf[4096];
    if (!getcwd(buf, sizeof(buf))) return flcc_nil();
    return fl_make_cstr(s, buf);
}
static CVar fl_os_chdir(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    const char *p = fl_os_check_path(s, m, 0, "chdir");
    return flcc_bool(chdir(p) == 0);
}
static int64_t fl_os_remove_all_rec(const char *path) {
    uint32_t mode = 0;
    if (!fl_os_stat_raw(path, &mode, (int64_t *) 0, (int64_t *) 0)) return 0;
    if ((mode & 0170000u) != 0040000u) {
        return unlink(path) == 0 ? 1 : 0;
    }
    int64_t cnt = 0;
    void *dp = opendir(path);
    if (dp) {
        while (1) {
            void *ent = readdir(dp);
            if (!ent) break;
            const char *name = (const char *) ent + 19;
            if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) continue;
            char child[4096];
            snprintf(child, sizeof(child), "%s/%s", path, name);
            cnt += fl_os_remove_all_rec(child);
        }
        closedir(dp);
    }
    if (rmdir(path) == 0) cnt++;
    return cnt;
}
static CVar fl_os_remove_all(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    const char *p = fl_os_check_path(s, m, 0, "remove_all");
    return flcc_int(fl_os_remove_all_rec(p));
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
    fl_table_rawset(s, ot, fl_make_cstr(s, "exists"), fl_make_native_closure(s, fl_os_exists));
    fl_table_rawset(s, ot, fl_make_cstr(s, "isfile"), fl_make_native_closure(s, fl_os_isfile));
    fl_table_rawset(s, ot, fl_make_cstr(s, "isdir"), fl_make_native_closure(s, fl_os_isdir));
    fl_table_rawset(s, ot, fl_make_cstr(s, "filesize"), fl_make_native_closure(s, fl_os_filesize));
    fl_table_rawset(s, ot, fl_make_cstr(s, "mtime"), fl_make_native_closure(s, fl_os_mtime));
    fl_table_rawset(s, ot, fl_make_cstr(s, "basename"), fl_make_native_closure(s, fl_os_basename));
    fl_table_rawset(s, ot, fl_make_cstr(s, "dirname"), fl_make_native_closure(s, fl_os_dirname));
    fl_table_rawset(s, ot, fl_make_cstr(s, "extension"), fl_make_native_closure(s, fl_os_extension));
    fl_table_rawset(s, ot, fl_make_cstr(s, "join"), fl_make_native_closure(s, fl_os_join));
    fl_table_rawset(s, ot, fl_make_cstr(s, "absolute"), fl_make_native_closure(s, fl_os_absolute));
    fl_table_rawset(s, ot, fl_make_cstr(s, "canonical"), fl_make_native_closure(s, fl_os_canonical));
    fl_table_rawset(s, ot, fl_make_cstr(s, "mkdir"), fl_make_native_closure(s, fl_os_mkdir));
    fl_table_rawset(s, ot, fl_make_cstr(s, "listdir"), fl_make_native_closure(s, fl_os_listdir));
    fl_table_rawset(s, ot, fl_make_cstr(s, "copy"), fl_make_native_closure(s, fl_os_copy));
    fl_table_rawset(s, ot, fl_make_cstr(s, "getcwd"), fl_make_native_closure(s, fl_os_getcwd));
    fl_table_rawset(s, ot, fl_make_cstr(s, "chdir"), fl_make_native_closure(s, fl_os_chdir));
    fl_table_rawset(s, ot, fl_make_cstr(s, "remove_all"), fl_make_native_closure(s, fl_os_remove_all));
    flcc_set_global(s, "os", t);
}
