// ini module: ini.decode, ini.encode
package main;

static void fl_ini_trim(const char *src, int start, int end, int *os, int *oe) {
    while (start < end && (src[start] == ' ' || src[start] == '\t' || src[start] == '\r')) start++;
    while (end > start && (src[end - 1] == ' ' || src[end - 1] == '\t' || src[end - 1] == '\r')) end--;
    *os = start;
    *oe = end;
}

static CVar fl_ini_decode(VarClosure *cl, CVar args_multi) {
    (void) cl;
    FakeluaState *s = g_active_state;
    int len = 0;
    const char *str = fl_check_str_arg(s, args_multi, 0, "ini.decode", &len);
    for (int i = 0; i < len; ++i) {
        if (str[i] == 0) FakeluaThrowError((State *) s, "INI parse error: embedded NUL");
    }
    CVar root = fl_table_new(s);
    char cur_sec[256];
    cur_sec[0] = 0;
    int pos = 0;
    int line_no = 0;
    while (pos < len) {
        line_no++;
        int lstart = pos;
        while (pos < len && str[pos] != '\n') pos++;
        int lend = pos;
        if (pos < len && str[pos] == '\n') pos++;
        int ts = 0;
        int te = 0;
        fl_ini_trim(str, lstart, lend, &ts, &te);
        if (ts >= te) continue;
        if (str[ts] == ';' || str[ts] == '#') continue;
        if (str[ts] == '[') {
            int close = ts + 1;
            while (close < te && str[close] != ']') close++;
            if (close >= te) {
                char msg[128];
                snprintf(msg, sizeof(msg), "INI parse error at line %d", line_no);
                FakeluaThrowError((State *) s, msg);
            }
            int sl = close - (ts + 1);
            if (sl >= 255) sl = 255;
            memcpy(cur_sec, str + ts + 1, (size_t) sl);
            cur_sec[sl] = 0;
            CVar sec_key = fl_make_cstr(s, cur_sec);
            CVar existing = fl_table_rawget(cvar_t(root), sec_key);
            if (existing.type_ == VAR_NIL) {
                fl_table_rawset(s, cvar_t(root), sec_key, fl_table_new(s));
            }
            continue;
        }
        int eq = ts;
        while (eq < te && str[eq] != '=' && str[eq] != ':') eq++;
        if (eq >= te) {
            char msg[128];
            snprintf(msg, sizeof(msg), "INI parse error at line %d", line_no);
            FakeluaThrowError((State *) s, msg);
        }
        int ks = 0;
        int ke = 0;
        fl_ini_trim(str, ts, eq, &ks, &ke);
        int vs = 0;
        int ve = 0;
        fl_ini_trim(str, eq + 1, te, &vs, &ve);
        for (int i = vs; i < ve; ++i) {
            if ((str[i] == ';' || str[i] == '#') && i > vs && (str[i - 1] == ' ' || str[i - 1] == '\t')) {
                fl_ini_trim(str, vs, i, &vs, &ve);
                break;
            }
        }
        CVar sec_key = fl_make_cstr(s, cur_sec);
        CVar sec_tbl = fl_table_rawget(cvar_t(root), sec_key);
        if (sec_tbl.type_ != VAR_TABLE) {
            sec_tbl = fl_table_new(s);
            fl_table_rawset(s, cvar_t(root), sec_key, sec_tbl);
        }
        CVar k_var = flcc_string(s, str + ks, ke - ks);
        int vlen = ve - vs;
        CVar v_var;
        if (vlen == 4 && memcmp(str + vs, "null", 4) == 0) {
            v_var = flcc_nil();
        } else if (vlen >= 2 && str[vs] == '0' && str[vs + 1] >= '0' && str[vs + 1] <= '9') {
            v_var = flcc_string(s, str + vs, vlen);
        } else {
            v_var = fl_parse_scalar_val(s, str + vs, vlen);
        }
        fl_table_rawset(s, cvar_t(sec_tbl), k_var, v_var);
    }
    return root;
}

static void fl_ini_append_val(FakeluaState *s, StrBuf *sb, CVar v) {
    if (v.type_ == VAR_NIL) return;
    if (v.type_ == VAR_BOOL) { sb->append(cvar_b(v) ? "true" : "false"); return; }
    if (v.type_ == VAR_INT) { sb->append_int(cvar_i(v)); return; }
    if (v.type_ == VAR_FLOAT) {
        char buf[64];
        snprintf(buf, sizeof(buf), "%.15g", cvar_f(v));
        sb->append(buf);
        return;
    }
    int len = 0;
    const char *cs = fl_cvar_str_ptr(s, v, &len);
    sb->append_n(cs, (size_t) len);
}

static void fl_ini_append_sanitized(StrBuf *sb, const char *s, int len, bool is_section) {
    for (int i = 0; i < len; ++i) {
        char c = s[i];
        if (c == '\0' || c == '\r' || c == '\n' || (is_section && (c == '[' || c == ']')) || (!is_section && (c == '=' || c == ':'))) {
            sb->push_char('_');
        } else {
            sb->push_char(c);
        }
    }
}

static CVar fl_ini_encode(VarClosure *cl, CVar args_multi) {
    (void) cl;
    FakeluaState *s = g_active_state;
    CVar a0 = flcc_arg(args_multi, 0);
    if (a0.type_ != VAR_TABLE) FakeluaThrowError((State *) s, "bad argument #1 to 'ini.encode' (table expected)");
    StrBuf sb;
    sb.init();
    int n = 0;
    FlKV *kvs = fl_collect_kvs(cvar_t(a0), &n);
    fl_sort_kvs_by_key_str(s, kvs, n);
    bool first_sec = true;
    for (int i = 0; i < n; ++i) {
        int slen = 0;
        const char *sname = fl_cvar_str_ptr(s, kvs[i].key, &slen);
        if (kvs[i].val.type_ == VAR_TABLE && cvar_t(kvs[i].val)) {
            if (!first_sec) sb.push_char('\n');
            first_sec = false;
            if (slen > 0) {
                sb.push_char('[');
                fl_ini_append_sanitized(&sb, sname, slen, true);
                sb.append("]\n");
            }
            int sn = 0;
            FlKV *skvs = fl_collect_kvs(cvar_t(kvs[i].val), &sn);
            fl_sort_kvs_by_key_str(s, skvs, sn);
            for (int j = 0; j < sn; ++j) {
                int klen = 0;
                const char *kname = fl_cvar_str_ptr(s, skvs[j].key, &klen);
                fl_ini_append_sanitized(&sb, kname, klen, false);
                sb.append(" = ");
                if (skvs[j].val.type_ == VAR_TABLE && cvar_t(skvs[j].val)) {
                    int an = 0;
                    FlKV *akvs = fl_collect_kvs(cvar_t(skvs[j].val), &an);
                    FlKV *ikvs = (FlKV *) malloc((size_t) (an + 1) * sizeof(FlKV));
                    FlKV *okvs = (FlKV *) malloc((size_t) (an + 1) * sizeof(FlKV));
                    int in_n = 0, on_n = 0;
                    for (int k = 0; k < an; ++k) {
                        if (akvs[k].key.type_ == VAR_INT) ikvs[in_n++] = akvs[k];
                        else okvs[on_n++] = akvs[k];
                    }
                    fl_sort_kvs_by_int(ikvs, in_n);
                    fl_sort_kvs_by_key_str(s, okvs, on_n);
                    int out_idx = 0;
                    for (int k = 0; k < in_n; ++k) { if (out_idx++ > 0) sb.append(", "); fl_ini_append_val(s, &sb, ikvs[k].val); }
                    for (int k = 0; k < on_n; ++k) { if (out_idx++ > 0) sb.append(", "); fl_ini_append_val(s, &sb, okvs[k].val); }
                    free(ikvs); free(okvs); free(akvs);
                } else {
                    fl_ini_append_val(s, &sb, skvs[j].val);
                }
                sb.push_char('\n');
            }
            free(skvs);
        } else {
            first_sec = false;
            sb.append_n(sname, (size_t) slen);
            sb.append(" = ");
            fl_ini_append_val(s, &sb, kvs[i].val);
            sb.push_char('\n');
        }
    }
    free(kvs);
    CVar res = flcc_string(s, sb.data, (int) sb.len);
    sb.destroy();
    return res;
}

void fl_register_lib_ini(FakeluaState *s) {
    CVar t = fl_table_new(s);
    fl_table_set_fn(s, t, "decode", fl_ini_decode);
    fl_table_set_fn(s, t, "encode", fl_ini_encode);
    flcc_set_global(s, "ini", t);
}
