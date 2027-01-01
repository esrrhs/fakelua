// url module: url.parse, url.format, url.encode, url.decode, url.encode_query, url.decode_query
package main;

static bool fl_url_is_unreserved(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
           c == '-' || c == '.' || c == '_' || c == '~';
}

static void fl_url_encode_buf(StrBuf *sb, const char *s, int len) {
    const char *hex = "0123456789ABCDEF";
    for (int i = 0; i < len; ++i) {
        unsigned char c = (unsigned char) s[i];
        if (fl_url_is_unreserved(c)) {
            sb->push_char((char) c);
        } else {
            sb->push_char('%');
            sb->push_char(hex[c >> 4]);
            sb->push_char(hex[c & 0xF]);
        }
    }
}

static int fl_url_hex(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void fl_url_decode_buf(FakeluaState *s, StrBuf *sb, const char *src, int len, bool plus_as_space) {
    for (int i = 0; i < len; ++i) {
        if (src[i] == '+' && plus_as_space) {
            sb->push_char(' ');
        } else if (src[i] == '%') {
            if (i + 2 >= len) {
                sb->destroy();
                FakeluaThrowError((State *) s, "url.decode: invalid percent-encoding");
            }
            int hi = fl_url_hex(src[i + 1]);
            int lo = fl_url_hex(src[i + 2]);
            if (hi < 0 || lo < 0) {
                sb->destroy();
                FakeluaThrowError((State *) s, "url.decode: invalid hex in percent-encoding");
            }
            sb->push_char((char) ((hi << 4) | lo));
            i += 2;
        } else {
            sb->push_char(src[i]);
        }
    }
}

static CVar fl_url_parse_query_tbl(FakeluaState *s, const char *q, int qlen) {
    CVar tbl = fl_table_new(s);
    int pos = 0;
    while (pos < qlen) {
        int amp = pos;
        while (amp < qlen && q[amp] != '&') amp++;
        if (amp > pos) {
            int eq = pos;
            while (eq < amp && q[eq] != '=') eq++;
            StrBuf kb;
            kb.init();
            fl_url_decode_buf(s, &kb, q + pos, eq - pos, true);
            StrBuf vb;
            vb.init();
            if (eq < amp) fl_url_decode_buf(s, &vb, q + eq + 1, amp - (eq + 1), true);
            fl_table_rawset(s, cvar_t(tbl), flcc_string(s, kb.data, (int) kb.len), flcc_string(s, vb.data, (int) vb.len));
            kb.destroy();
            vb.destroy();
        }
        pos = amp + 1;
    }
    return tbl;
}

static CVar fl_url_parse(VarClosure *cl, CVar args_multi) {
    (void) cl;
    FakeluaState *s = g_active_state;
    int len = 0;
    const char *str = fl_check_str_arg(s, args_multi, 0, "url.parse", &len);
    CVar tbl = fl_table_new(s);
    fl_table_set_str(s, tbl, "href", str, len);

    int pos = 0;
    int end = len;

    // Fragment (#...)
    for (int i = 0; i < end; ++i) {
        if (str[i] == '#') {
            fl_table_set_str(s, tbl, "fragment", str + i + 1, end - (i + 1));
            end = i;
            break;
        }
    }
    // Query (?...)
    for (int i = 0; i < end; ++i) {
        if (str[i] == '?') {
            int qlen = end - (i + 1);
            fl_table_set_str(s, tbl, "query", str + i + 1, qlen);
            fl_table_rawset(s, cvar_t(tbl), fl_make_cstr(s, "params"), fl_url_parse_query_tbl(s, str + i + 1, qlen));
            end = i;
            break;
        }
    }
    // Scheme (alpha *(alpha / digit / + / - / . ) ':')
    int colon = -1;
    for (int i = 0; i < end; ++i) {
        char c = str[i];
        if (c == ':') { colon = i; break; }
        if (c == '/' || c == '?' || c == '#') break;
    }
    if (colon > 0) {
        fl_table_set_str(s, tbl, "scheme", str, colon);
        pos = colon + 1;
    }
    // Authority (//...)
    if (pos + 1 < end && str[pos] == '/' && str[pos + 1] == '/') {
        pos += 2;
        int auth_end = pos;
        while (auth_end < end && str[auth_end] != '/') auth_end++;
        int host_start = pos;
        int at = -1;
        for (int i = pos; i < auth_end; ++i) {
            if (str[i] == '@') { at = i; break; }
        }
        if (at >= 0) {
            int ucolon = -1;
            for (int i = pos; i < at; ++i) {
                if (str[i] == ':') { ucolon = i; break; }
            }
            if (ucolon >= 0) {
                fl_table_set_str(s, tbl, "user", str + pos, ucolon - pos);
                fl_table_set_str(s, tbl, "password", str + ucolon + 1, at - (ucolon + 1));
            } else {
                fl_table_set_str(s, tbl, "user", str + pos, at - pos);
            }
            host_start = at + 1;
        }
        int host_end = auth_end;
        int pcolon = -1;
        if (host_start < auth_end && str[host_start] == '[') {
            int rb = host_start;
            while (rb < auth_end && str[rb] != ']') rb++;
            if (rb + 1 < auth_end && str[rb + 1] == ':') pcolon = rb + 1;
        } else {
            for (int i = auth_end - 1; i >= host_start; --i) {
                if (str[i] == ':') { pcolon = i; break; }
            }
        }
        if (pcolon >= 0) {
            host_end = pcolon;
            int plen = auth_end - (pcolon + 1);
            fl_table_set_str(s, tbl, "port_str", str + pcolon + 1, plen);
            char pbuf[32];
            int cp = plen < 31 ? plen : 31;
            memcpy(pbuf, str + pcolon + 1, (size_t) cp);
            pbuf[cp] = 0;
            fl_table_set_int(s, tbl, "port", (int64_t) strtoll(pbuf, (char **) 0, 10));
        }
        fl_table_set_str(s, tbl, "host", str + host_start, host_end - host_start);
        pos = auth_end;
    }
    fl_table_set_str(s, tbl, "path", str + pos, end - pos);
    return tbl;
}

static CVar fl_url_format(VarClosure *cl, CVar args_multi) {
    (void) cl;
    FakeluaState *s = g_active_state;
    CVar a0 = flcc_arg(args_multi, 0);
    if (a0.type_ != VAR_TABLE || !cvar_t(a0)) FakeluaThrowError((State *) s, "bad argument #1 to 'url.format' (table expected)");
    StrBuf sb;
    sb.init();
    CVar scheme = fl_table_get_cstr(s, a0, "scheme");
    if (scheme.type_ != VAR_NIL) {
        int l = 0; const char *cs = fl_cvar_str_ptr(s, scheme, &l);
        sb.append_n(cs, (size_t) l);
        sb.push_char(':');
    }
    CVar host = fl_table_get_cstr(s, a0, "host");
    if (host.type_ != VAR_NIL) {
        sb.append("//");
        CVar user = fl_table_get_cstr(s, a0, "user");
        CVar pass = fl_table_get_cstr(s, a0, "password");
        if (user.type_ != VAR_NIL) {
            int l = 0; const char *cs = fl_cvar_str_ptr(s, user, &l);
            sb.append_n(cs, (size_t) l);
            if (pass.type_ != VAR_NIL) {
                sb.push_char(':');
                int pl = 0; const char *ps = fl_cvar_str_ptr(s, pass, &pl);
                sb.append_n(ps, (size_t) pl);
            }
            sb.push_char('@');
        }
        int hl = 0; const char *hs = fl_cvar_str_ptr(s, host, &hl);
        sb.append_n(hs, (size_t) hl);
        CVar port = fl_table_get_cstr(s, a0, "port");
        if (port.type_ != VAR_NIL) {
            sb.push_char(':');
            if (port.type_ == VAR_INT) sb.append_int(cvar_i(port));
            else if (port.type_ == VAR_FLOAT) sb.append_int((int64_t) cvar_f(port));
            else {
                int pl = 0; const char *ps = fl_cvar_str_ptr(s, port, &pl);
                sb.append_n(ps, (size_t) pl);
            }
        }
    }
    CVar path = fl_table_get_cstr(s, a0, "path");
    if (path.type_ != VAR_NIL) {
        int pl = 0; const char *ps = fl_cvar_str_ptr(s, path, &pl);
        sb.append_n(ps, (size_t) pl);
    }
    CVar params = fl_table_get_cstr(s, a0, "params");
    CVar query = fl_table_get_cstr(s, a0, "query");
    if (params.type_ == VAR_TABLE && cvar_t(params)) {
        int n = 0;
        FlKV *kvs = fl_collect_kvs(cvar_t(params), &n);
        if (n > 0) {
            sb.push_char('?');
            for (int i = 0; i < n; ++i) {
                if (i > 0) sb.push_char('&');
                int kl = 0; const char *ks = fl_cvar_str_ptr(s, kvs[i].key, &kl);
                int vl = 0; const char *vs = fl_cvar_str_ptr(s, kvs[i].val, &vl);
                fl_url_encode_buf(&sb, ks, kl);
                sb.push_char('=');
                fl_url_encode_buf(&sb, vs, vl);
            }
        }
        free(kvs);
    } else if (query.type_ != VAR_NIL) {
        int ql = 0; const char *qs = fl_cvar_str_ptr(s, query, &ql);
        if (ql > 0) { sb.push_char('?'); sb.append_n(qs, (size_t) ql); }
    }
    CVar frag = fl_table_get_cstr(s, a0, "fragment");
    if (frag.type_ != VAR_NIL) {
        int fl = 0; const char *fs = fl_cvar_str_ptr(s, frag, &fl);
        sb.push_char('#');
        sb.append_n(fs, (size_t) fl);
    }
    CVar res = flcc_string(s, sb.data, (int) sb.len);
    sb.destroy();
    return res;
}

static CVar fl_url_encode(VarClosure *cl, CVar args_multi) {
    (void) cl;
    FakeluaState *s = g_active_state;
    int len = 0;
    const char *str = fl_check_str_arg(s, args_multi, 0, "url.encode", &len);
    StrBuf sb;
    sb.init();
    fl_url_encode_buf(&sb, str, len);
    CVar res = flcc_string(s, sb.data, (int) sb.len);
    sb.destroy();
    return res;
}

static CVar fl_url_decode(VarClosure *cl, CVar args_multi) {
    (void) cl;
    FakeluaState *s = g_active_state;
    int len = 0;
    const char *str = fl_check_str_arg(s, args_multi, 0, "url.decode", &len);
    StrBuf sb;
    sb.init();
    fl_url_decode_buf(s, &sb, str, len, true);
    CVar res = flcc_string(s, sb.data, (int) sb.len);
    sb.destroy();
    return res;
}

static CVar fl_url_encode_query(VarClosure *cl, CVar args_multi) {
    (void) cl;
    FakeluaState *s = g_active_state;
    CVar a0 = flcc_arg(args_multi, 0);
    if (a0.type_ != VAR_TABLE || !cvar_t(a0)) FakeluaThrowError((State *) s, "bad argument #1 to 'url.encode_query' (table expected)");
    StrBuf sb;
    sb.init();
    int n = 0;
    FlKV *kvs = fl_collect_kvs(cvar_t(a0), &n);
    for (int i = 0; i < n; ++i) {
        if (i > 0) sb.push_char('&');
        int kl = 0; const char *ks = fl_cvar_str_ptr(s, kvs[i].key, &kl);
        int vl = 0; const char *vs = fl_cvar_str_ptr(s, kvs[i].val, &vl);
        fl_url_encode_buf(&sb, ks, kl);
        sb.push_char('=');
        fl_url_encode_buf(&sb, vs, vl);
    }
    free(kvs);
    CVar res = flcc_string(s, sb.data, (int) sb.len);
    sb.destroy();
    return res;
}

static CVar fl_url_decode_query(VarClosure *cl, CVar args_multi) {
    (void) cl;
    FakeluaState *s = g_active_state;
    int len = 0;
    const char *str = fl_check_str_arg(s, args_multi, 0, "url.decode_query", &len);
    return fl_url_parse_query_tbl(s, str, len);
}

void fl_register_lib_url(FakeluaState *s) {
    CVar t = fl_table_new(s);
    fl_table_set_fn(s, t, "parse", fl_url_parse);
    fl_table_set_fn(s, t, "format", fl_url_format);
    fl_table_set_fn(s, t, "encode", fl_url_encode);
    fl_table_set_fn(s, t, "decode", fl_url_decode);
    fl_table_set_fn(s, t, "encode_query", fl_url_encode_query);
    fl_table_set_fn(s, t, "decode_query", fl_url_decode_query);
    flcc_set_global(s, "url", t);
}
