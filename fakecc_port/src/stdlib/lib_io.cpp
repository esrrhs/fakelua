// Lua 5.4 io standard library in FakeCC .cpp dialect.
package main;
static VarString *fl_io_touch_vs(CVar v) { return cvar_s(v); }


static CVar g_file_mt;
static CVar g_default_in;
static CVar g_default_out;

static FILE *fl_io_get_fp(FakeluaState *s, CVar fh, bool allow_closed) {
    if (fh.type_ != VAR_TABLE || !cvar_t(fh)) {
        FakeluaThrowError((State *) s, "bad argument (FILE* expected)");
    }
    CVar closed = fl_table_rawget(cvar_t(fh), fl_make_cstr(s, "__fl_closed"));
    if (closed.type_ == VAR_BOOL && cvar_b(closed)) {
        if (allow_closed) return (FILE *) 0;
        FakeluaThrowError((State *) s, "attempt to use a closed file");
    }
    CVar fpv = fl_table_rawget(cvar_t(fh), fl_make_cstr(s, "__fl_fp"));
    if (fpv.type_ != VAR_INT || cvar_i(fpv) == 0) {
        if (allow_closed) return (FILE *) 0;
        FakeluaThrowError((State *) s, "attempt to use a closed file");
    }
    return (FILE *) (uintptr_t) cvar_i(fpv);
}

static bool fl_io_is_handle(FakeluaState *s, CVar v) {
    if (v.type_ != VAR_TABLE || !cvar_t(v)) return false;
    CVar tag = fl_table_rawget(cvar_t(v), fl_make_cstr(s, "__fl_file"));
    return tag.type_ == VAR_BOOL && cvar_b(tag);
}

static CVar fl_io_wrap_file(FakeluaState *s, FILE *fp, bool no_close) {
    CVar fh = fl_table_new(s);
    VarTable *t = cvar_t(fh);
    fl_table_rawset(s, t, fl_make_cstr(s, "__fl_file"), flcc_bool(true));
    fl_table_rawset(s, t, fl_make_cstr(s, "__fl_fp"), flcc_int((int64_t) (uintptr_t) fp));
    fl_table_rawset(s, t, fl_make_cstr(s, "__fl_closed"), flcc_bool(false));
    fl_table_rawset(s, t, fl_make_cstr(s, "__fl_noclose"), flcc_bool(no_close));
    fl_set_metatable(s, t, cvar_t(g_file_mt));
    return fh;
}

static CVar fl_io_read_one(FakeluaState *s, FILE *fp, CVar fmt) {
    if (fmt.type_ == VAR_INT) {
        int64_t n = cvar_i(fmt);
        if (n == 0) {
            int c = fgetc(fp);
            if (c == -1) return flcc_nil();
            ungetc(c, fp);
            return flcc_string(s, "", 0);
        }
        if (n < 0 || n > 67108864LL) FakeluaThrowError((State *) s, "bad argument to 'read' (count out of range)");
        char *buf = (char *) malloc((size_t) n);
        size_t got = fread(buf, 1, (size_t) n, fp);
        if (got == 0) { free(buf); return flcc_nil(); }
        CVar res = flcc_string(s, buf, (int) got);
        free(buf);
        return res;
    }
    if (fmt.type_ == VAR_FLOAT) {
        int64_t n = fl_m_int(s, fmt, "read");
        return fl_io_read_one(s, fp, flcc_int(n));
    }
    const char *f = "l";
    if (fmt.type_ == VAR_STRING && cvar_s(fmt)) {
        f = fl_cvar_cstr(s, fmt, (int *) 0);
        if ((f[0] >= '0' && f[0] <= '9') || f[0] == '-' || f[0] == '+') {
            int64_t n = fl_m_int(s, fmt, "read");
            return fl_io_read_one(s, fp, flcc_int(n));
        }
        if (f[0] == '*') f++;
        if (f[0] != 'a' && f[0] != 'l' && f[0] != 'L' && f[0] != 'n') {
            FakeluaThrowError((State *) s, "invalid format in 'read'");
        }
    } else if (fmt.type_ != VAR_NIL) {
        FakeluaThrowError((State *) s, "invalid format in 'read'");
    }
    if (f[0] == 'a') {
        StrBuf sb;
        sb.init();
        char tmp[4096];
        while (1) {
            size_t got = fread(tmp, 1, sizeof(tmp), fp);
            if (got > 0) sb.append_n(tmp, got);
            if (got < sizeof(tmp)) break;
        }
        CVar res = flcc_string(s, sb.data, (int) sb.len);
        sb.destroy();
        return res;
    }
    if (f[0] == 'l' || f[0] == 'L') {
        bool keep_nl = (f[0] == 'L');
        StrBuf sb;
        sb.init();
        int c = fgetc(fp);
        if (c == -1) { sb.destroy(); return flcc_nil(); }
        while (c != -1) {
            if (c == '\n') {
                if (keep_nl) sb.push_char('\n');
                break;
            }
            sb.push_char((char) c);
            c = fgetc(fp);
        }
        CVar res = flcc_string(s, sb.data, (int) sb.len);
        sb.destroy();
        return res;
    }
    if (f[0] == 'n') {
        int c = fgetc(fp);
        while (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v') c = fgetc(fp);
        if (c == -1) return flcc_nil();
        char numbuf[128];
        int ni = 0;
        if (c == '+' || c == '-') { numbuf[ni++] = (char) c; c = fgetc(fp); }
        bool is_float = false;
        while (c != -1 && ni < 120) {
            if ((c >= '0' && c <= '9') || c == '.' || c == 'e' || c == 'E' || c == 'x' || c == 'X' ||
                (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F') ||
                c == 'i' || c == 'n' || c == 'I' || c == 'N') {
                if (c == '.' || c == 'e' || c == 'E') is_float = true;
                numbuf[ni++] = (char) c;
                c = fgetc(fp);
            } else {
                ungetc(c, fp);
                break;
            }
        }
        numbuf[ni] = 0;
        if (ni == 0) return flcc_nil();
        char *endp = (char *) 0;
        if (!is_float) {
            long long iv = strtoll(numbuf, &endp, 0);
            if (endp && *endp == 0) return flcc_int((int64_t) iv);
        }
        double fv = strtod(numbuf, &endp);
        if (endp && *endp == 0) return flcc_float(fv);
        return flcc_nil();
    }
    FakeluaThrowError((State *) s, "invalid format in file:read");
    return flcc_nil();
}

static CVar fl_file_read(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument #1 to 'read'");
    FILE *fp = fl_io_get_fp(s, m->vars[0], false);
    if (m->count == 1) {
        return fl_io_read_one(s, fp, fl_make_cstr(s, "l"));
    }
    int n = (int) m->count - 1;
    CVar tmp[64];
    int got = 0;
    for (int i = 0; i < n && i < 64; ++i) {
        CVar v = fl_io_read_one(s, fp, m->vars[i + 1]);
        tmp[got++] = v;
        if (v.type_ == VAR_NIL) break;
    }
    if (got == 1) return tmp[0];
    CVar res = FakeluaAllocMultiCVar((State *) s, got);
    for (int i = 0; i < got; ++i) cvar_m(res)->vars[i] = tmp[i];
    return res;
}

static CVar fl_file_write(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument #1 to 'write'");
    FILE *fp = fl_io_get_fp(s, m->vars[0], false);
    for (uint32_t i = 1; i < m->count; ++i) {
        CVar av = m->vars[i];
        if (av.type_ != VAR_STRING && av.type_ != VAR_INT && av.type_ != VAR_FLOAT) {
            FakeluaThrowError((State *) s, "bad argument to 'write' (string expected)");
        }
        CVar sv = fl_value_to_string(s, av);
        if (sv.type_ == VAR_STRING && cvar_s(sv)) {
            fwrite(cvar_s(sv)->data_, 1, (size_t) cvar_s(sv)->size_, fp);
        }
    }
    return m->vars[0];
}

static CVar fl_file_flush(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument #1 to 'flush'");
    FILE *fp = fl_io_get_fp(s, m->vars[0], false);
    fflush(fp);
    return flcc_bool(true);
}

static CVar fl_file_close(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    CVar fh = (m && m->count >= 1) ? m->vars[0] : g_default_out;
    FILE *fp = fl_io_get_fp(s, fh, true);
    if (!fp) return flcc_nil();
    CVar nc = fl_table_rawget(cvar_t(fh), fl_make_cstr(s, "__fl_noclose"));
    if (nc.type_ == VAR_BOOL && cvar_b(nc)) {
        CVar res = FakeluaAllocMultiCVar((State *) s, 2);
        cvar_m(res)->vars[0] = flcc_nil();
        cvar_m(res)->vars[1] = fl_make_cstr(s, "cannot close standard file");
        return res;
    }
    CVar isp = fl_table_rawget(cvar_t(fh), fl_make_cstr(s, "__fl_ispopen"));
    bool is_popen = (isp.type_ == VAR_BOOL && cvar_b(isp));
    int rc = is_popen ? pclose(fp) : fclose(fp);
    fl_table_rawset(s, cvar_t(fh), fl_make_cstr(s, "__fl_closed"), flcc_bool(true));
    fl_table_rawset(s, cvar_t(fh), fl_make_cstr(s, "__fl_fp"), flcc_int(0));
    if (is_popen) {
        CVar res = FakeluaAllocMultiCVar((State *) s, 3);
        int code = (rc >> 8) & 0xFF;
        cvar_m(res)->vars[0] = (rc == 0) ? flcc_bool(true) : flcc_nil();
        cvar_m(res)->vars[1] = fl_make_cstr(s, "exit");
        cvar_m(res)->vars[2] = flcc_int((int64_t) code);
        return res;
    }
    return flcc_bool(rc == 0);
}

static CVar fl_file_seek(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument #1 to 'seek'");
    FILE *fp = fl_io_get_fp(s, m->vars[0], false);
    int whence = FL_SEEK_CUR;
    if (m->count >= 2 && m->vars[1].type_ == VAR_STRING && cvar_s(m->vars[1])) {
        const char *w = fl_cvar_cstr(s, m->vars[1], (int *) 0);
        if (strcmp(w, "set") == 0) whence = FL_SEEK_SET;
        else if (strcmp(w, "cur") == 0) whence = FL_SEEK_CUR;
        else if (strcmp(w, "end") == 0) whence = FL_SEEK_END;
        else FakeluaThrowError((State *) s, "invalid option to 'seek'");
    }
    long off = (m->count >= 3 && m->vars[2].type_ != VAR_NIL)
                   ? (long) (m->vars[2].type_ == VAR_INT ? cvar_i(m->vars[2]) : (int64_t) cvar_f(m->vars[2]))
                   : 0;
    if (fseek(fp, off, whence) != 0) return flcc_nil();
    return flcc_int((int64_t) ftell(fp));
}

static CVar fl_lines_iter(VarClosure *cl, CVar args);

static CVar fl_make_lines_closure(FakeluaState *s, CVar fh) {
    VarClosure *cl = (VarClosure *) FakeluaAlloc((State *) s, sizeof(VarClosure) + sizeof(void *), true);
    cl->func_ptr = (void *) fl_lines_iter;
    cl->upvalue_count = 1;
    cl->expected_arg_count = 1;
    cl->is_vararg = true;
    cl->code_str = (const char *) 0;
    CVar *box = (CVar *) FakeluaAlloc((State *) s, sizeof(CVar), true);
    *box = fh;
    cl->upvalues[0] = box;
    return cvar_from_cl(cl);
}

static CVar fl_lines_iter(VarClosure *cl, CVar args) {
    FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    CVar fh = (cl && cl->upvalue_count >= 1 && cl->upvalues[0])
                  ? *cl->upvalues[0]
                  : ((m && m->count >= 1) ? m->vars[0] : flcc_nil());
    if (fh.type_ != VAR_TABLE || !cvar_t(fh)) return flcc_nil();
    FILE *fp = fl_io_get_fp(s, fh, true);
    if (!fp) return flcc_nil();
    CVar line = fl_io_read_one(s, fp, fl_make_cstr(s, "l"));
    if (line.type_ == VAR_NIL) {
        CVar autoclose = fl_table_rawget(cvar_t(fh), fl_make_cstr(s, "__fl_autoclose"));
        if (autoclose.type_ == VAR_BOOL && cvar_b(autoclose)) {
            fclose(fp);
            fl_table_rawset(s, cvar_t(fh), fl_make_cstr(s, "__fl_closed"), flcc_bool(true));
            fl_table_rawset(s, cvar_t(fh), fl_make_cstr(s, "__fl_fp"), flcc_int(0));
        }
    }
    return line;
}

static CVar fl_file_setvbuf(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 2) FakeluaThrowError((State *) s, "bad argument to 'setvbuf'");
    FILE *fp = fl_io_get_fp(s, m->vars[0], false);
    if (m->vars[1].type_ != VAR_STRING || !cvar_s(m->vars[1])) {
        FakeluaThrowError((State *) s, "bad argument #2 to 'setvbuf' (string expected)");
    }
    const char *mode = fl_cvar_cstr(s, m->vars[1], (int *) 0);
    int imode = 0;
    if (strcmp(mode, "no") == 0) imode = 2;
    else if (strcmp(mode, "full") == 0) imode = 0;
    else if (strcmp(mode, "line") == 0) imode = 1;
    else FakeluaThrowError((State *) s, "invalid option to 'setvbuf'");
    size_t sz = 0;
    if (m->count >= 3 && m->vars[2].type_ != VAR_NIL) {
        int64_t v = m->vars[2].type_ == VAR_INT ? cvar_i(m->vars[2]) : (int64_t) cvar_f(m->vars[2]);
        if (v > 0) sz = (size_t) v;
    }
    if (sz > 16u * 1024u * 1024u) FakeluaThrowError((State *) s, "buffer size too large in 'setvbuf'");
    if (setvbuf(fp, (char *) 0, imode, sz) != 0) return flcc_nil();
    return m->vars[0];
}

static CVar fl_file_lines(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument #1 to 'lines'");
    return fl_make_lines_closure(s, m->vars[0]);
}

static CVar fl_io_open(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1 || m->vars[0].type_ != VAR_STRING || !cvar_s(m->vars[0])) {
        FakeluaThrowError((State *) s, "bad argument #1 to 'io.open' (string expected)");
    }
    const char *path = fl_cvar_cstr(s, m->vars[0], (int *) 0);
    const char *mode = "r";
    if (m->count >= 2 && m->vars[1].type_ != VAR_NIL) {
        if (m->vars[1].type_ != VAR_STRING || !cvar_s(m->vars[1])) {
            FakeluaThrowError((State *) s, "bad argument #2 to 'io.open' (string expected)");
        }
        mode = fl_cvar_cstr(s, m->vars[1], (int *) 0);
    }
    FILE *fp = fopen(path, mode);
    if (!fp) {
        CVar res = FakeluaAllocMultiCVar((State *) s, 2);
        cvar_m(res)->vars[0] = flcc_nil();
        cvar_m(res)->vars[1] = fl_make_cstr(s, "cannot open file");
        return res;
    }
    return fl_io_wrap_file(s, fp, false);
}

static CVar fl_io_popen(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1 || m->vars[0].type_ != VAR_STRING || !cvar_s(m->vars[0])) {
        FakeluaThrowError((State *) s, "bad argument #1 to 'io.popen' (string expected)");
    }
    const char *cmd = fl_cvar_cstr(s, m->vars[0], (int *) 0);
    if (cmd[0] == 0) {
        CVar res = FakeluaAllocMultiCVar((State *) s, 2);
        cvar_m(res)->vars[0] = flcc_nil();
        cvar_m(res)->vars[1] = fl_make_cstr(s, "missing command");
        return res;
    }
    const char *mode = (m->count >= 2 && m->vars[1].type_ == VAR_STRING && cvar_s(m->vars[1]))
                           ? fl_cvar_cstr(s, m->vars[1], (int *) 0) : "r";
    FILE *fp = popen(cmd, mode);
    if (!fp) {
        CVar res = FakeluaAllocMultiCVar((State *) s, 2);
        cvar_m(res)->vars[0] = flcc_nil();
        cvar_m(res)->vars[1] = fl_make_cstr(s, "cannot open pipe");
        return res;
    }
    CVar fh = fl_io_wrap_file(s, fp, false);
    fl_table_rawset(s, cvar_t(fh), fl_make_cstr(s, "__fl_ispopen"), flcc_bool(true));
    return fh;
}

static CVar fl_io_tmpfile(VarClosure *cl, CVar args) {
    (void) cl; (void) args; FakeluaState *s = g_active_state;
    FILE *fp = tmpfile();
    if (!fp) return flcc_nil();
    return fl_io_wrap_file(s, fp, false);
}

static CVar fl_io_type(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1 || !fl_io_is_handle(s, m->vars[0])) return flcc_nil();
    FILE *fp = fl_io_get_fp(s, m->vars[0], true);
    return fl_make_cstr(s, fp ? "file" : "closed file");
}

static CVar fl_io_read(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    int n = m ? (int) m->count : 0;
    CVar call_m = FakeluaAllocMultiCVar((State *) s, n + 1);
    cvar_m(call_m)->vars[0] = g_default_in;
    for (int i = 0; i < n; ++i) cvar_m(call_m)->vars[i + 1] = m->vars[i];
    return fl_file_read(cl, call_m);
}

static CVar fl_io_write(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    int n = m ? (int) m->count : 0;
    CVar call_m = FakeluaAllocMultiCVar((State *) s, n + 1);
    cvar_m(call_m)->vars[0] = g_default_out;
    for (int i = 0; i < n; ++i) cvar_m(call_m)->vars[i + 1] = m->vars[i];
    return fl_file_write(cl, call_m);
}

static CVar fl_io_flush(VarClosure *cl, CVar args) {
    (void) cl; (void) args; FakeluaState *s = g_active_state;
    FILE *fp = fl_io_get_fp(s, g_default_out, false);
    fflush(fp);
    return flcc_bool(true);
}

static CVar fl_io_input(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count == 0 || m->vars[0].type_ == VAR_NIL) return g_default_in;
    if (m->vars[0].type_ == VAR_STRING && cvar_s(m->vars[0])) {
        FILE *fp = fopen(fl_cvar_cstr(s, m->vars[0], (int *) 0), "r");
        if (!fp) FakeluaThrowError((State *) s, "cannot open input file");
        g_default_in = fl_io_wrap_file(s, fp, false);
    } else {
        g_default_in = m->vars[0];
    }
    return g_default_in;
}

static CVar fl_io_output(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count == 0 || m->vars[0].type_ == VAR_NIL) return g_default_out;
    if (m->vars[0].type_ == VAR_STRING && cvar_s(m->vars[0])) {
        FILE *fp = fopen(fl_cvar_cstr(s, m->vars[0], (int *) 0), "w");
        if (!fp) FakeluaThrowError((State *) s, "cannot open output file");
        g_default_out = fl_io_wrap_file(s, fp, false);
    } else {
        g_default_out = m->vars[0];
    }
    return g_default_out;
}

static CVar fl_io_lines(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    CVar fh = g_default_in;
    if (m && m->count >= 1 && m->vars[0].type_ == VAR_STRING && cvar_s(m->vars[0])) {
        FILE *fp = fopen(fl_cvar_cstr(s, m->vars[0], (int *) 0), "r");
        if (!fp) FakeluaThrowError((State *) s, "cannot open file in io.lines");
        fh = fl_io_wrap_file(s, fp, false);
        fl_table_rawset(s, cvar_t(fh), fl_make_cstr(s, "__fl_autoclose"), flcc_bool(true));
    }
    return fl_make_lines_closure(s, fh);
}

void fl_register_lib_io(FakeluaState *s) {
    CVar methods = fl_table_new(s);
    VarTable *mt_m = cvar_t(methods);
    fl_table_rawset(s, mt_m, fl_make_cstr(s, "read"), fl_make_native_closure(s, fl_file_read));
    fl_table_rawset(s, mt_m, fl_make_cstr(s, "write"), fl_make_native_closure(s, fl_file_write));
    fl_table_rawset(s, mt_m, fl_make_cstr(s, "close"), fl_make_native_closure(s, fl_file_close));
    fl_table_rawset(s, mt_m, fl_make_cstr(s, "flush"), fl_make_native_closure(s, fl_file_flush));
    fl_table_rawset(s, mt_m, fl_make_cstr(s, "seek"), fl_make_native_closure(s, fl_file_seek));
    fl_table_rawset(s, mt_m, fl_make_cstr(s, "lines"), fl_make_native_closure(s, fl_file_lines));
    fl_table_rawset(s, mt_m, fl_make_cstr(s, "setvbuf"), fl_make_native_closure(s, fl_file_setvbuf));

    g_file_mt = fl_table_new(s);
    fl_table_rawset(s, cvar_t(g_file_mt), fl_make_cstr(s, "__index"), methods);
    fl_table_rawset(s, cvar_t(g_file_mt), fl_make_cstr(s, "__close"), fl_make_native_closure(s, fl_file_close));

    g_default_in = fl_io_wrap_file(s, stdin, true);
    g_default_out = fl_io_wrap_file(s, stdout, true);
    CVar f_err = fl_io_wrap_file(s, stderr, true);

    CVar t = fl_table_new(s);
    VarTable *it = cvar_t(t);
    fl_table_rawset(s, it, fl_make_cstr(s, "open"), fl_make_native_closure(s, fl_io_open));
    fl_table_rawset(s, it, fl_make_cstr(s, "close"), fl_make_native_closure(s, fl_file_close));
    fl_table_rawset(s, it, fl_make_cstr(s, "read"), fl_make_native_closure(s, fl_io_read));
    fl_table_rawset(s, it, fl_make_cstr(s, "write"), fl_make_native_closure(s, fl_io_write));
    fl_table_rawset(s, it, fl_make_cstr(s, "flush"), fl_make_native_closure(s, fl_io_flush));
    fl_table_rawset(s, it, fl_make_cstr(s, "lines"), fl_make_native_closure(s, fl_io_lines));
    fl_table_rawset(s, it, fl_make_cstr(s, "input"), fl_make_native_closure(s, fl_io_input));
    fl_table_rawset(s, it, fl_make_cstr(s, "output"), fl_make_native_closure(s, fl_io_output));
    fl_table_rawset(s, it, fl_make_cstr(s, "tmpfile"), fl_make_native_closure(s, fl_io_tmpfile));
    fl_table_rawset(s, it, fl_make_cstr(s, "popen"), fl_make_native_closure(s, fl_io_popen));
    fl_table_rawset(s, it, fl_make_cstr(s, "type"), fl_make_native_closure(s, fl_io_type));
    fl_table_rawset(s, it, fl_make_cstr(s, "stdin"), g_default_in);
    fl_table_rawset(s, it, fl_make_cstr(s, "stdout"), g_default_out);
    fl_table_rawset(s, it, fl_make_cstr(s, "stderr"), f_err);
    flcc_set_global(s, "io", t);
}
