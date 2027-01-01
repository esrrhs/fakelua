// toml module: toml.decode, toml.encode
package main;

const int FL_TOML_MAX_DEPTH = 64;

typedef struct FlTomlParser {
    FakeluaState *s;
    const char *src;
    int len;
    int pos;
    int depth;
} FlTomlParser;

static void fl_toml_skip_ws(FlTomlParser *p) {
    while (p->pos < p->len && (p->src[p->pos] == ' ' || p->src[p->pos] == '\t')) p->pos++;
}

static void fl_toml_skip_ws_nl_comments(FlTomlParser *p) {
    while (p->pos < p->len) {
        char c = p->src[p->pos];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            p->pos++;
        } else if (c == '#') {
            while (p->pos < p->len && p->src[p->pos] != '\n') p->pos++;
        } else {
            break;
        }
    }
}

static void fl_toml_check_nesting(FakeluaState *s, const char *str, int len) {
    int depth = 0;
    int mode = 0;
    for (int i = 0; i < len; ++i) {
        char c = str[i];
        if (mode == 1) {
            if (c == '\\' && i + 1 < len) i++;
            else if (c == '"' || c == '\n') mode = 0;
            continue;
        }
        if (mode == 2) {
            if (c == '\'' || c == '\n') mode = 0;
            continue;
        }
        if (mode == 3) {
            if (c == '\\' && i + 1 < len) i++;
            else if (c == '"' && i + 2 < len && str[i + 1] == '"' && str[i + 2] == '"') { i += 2; mode = 0; }
            continue;
        }
        if (mode == 4) {
            if (c == '\'' && i + 2 < len && str[i + 1] == '\'' && str[i + 2] == '\'') { i += 2; mode = 0; }
            continue;
        }
        if (c == '#') { while (i + 1 < len && str[i + 1] != '\n') i++; continue; }
        if (c == '"') {
            if (i + 2 < len && str[i + 1] == '"' && str[i + 2] == '"') { i += 2; mode = 3; }
            else mode = 1;
            continue;
        }
        if (c == '\'') {
            if (i + 2 < len && str[i + 1] == '\'' && str[i + 2] == '\'') { i += 2; mode = 4; }
            else mode = 2;
            continue;
        }
        if (c == '[' || c == '{') {
            depth++;
            if (depth > FL_TOML_MAX_DEPTH) FakeluaThrowError((State *) s, "TOML decode: nesting too deep");
        } else if ((c == ']' || c == '}') && depth > 0) {
            depth--;
        }
    }
}

static CVar fl_toml_parse_string(FlTomlParser *p) {
    char q = p->src[p->pos];
    bool multiline = (p->pos + 2 < p->len && p->src[p->pos + 1] == q && p->src[p->pos + 2] == q);
    p->pos += multiline ? 3 : 1;
    if (multiline) {
        if (p->pos < p->len && p->src[p->pos] == '\r') p->pos++;
        if (p->pos < p->len && p->src[p->pos] == '\n') p->pos++;
    }
    StrBuf sb;
    sb.init();
    while (p->pos < p->len) {
        if (multiline) {
            if (p->src[p->pos] == q && p->pos + 2 < p->len && p->src[p->pos + 1] == q && p->src[p->pos + 2] == q) {
                p->pos += 3;
                CVar res = flcc_string(p->s, sb.data, (int) sb.len);
                sb.destroy();
                return res;
            }
        } else {
            if (p->src[p->pos] == q) {
                p->pos++;
                CVar res = flcc_string(p->s, sb.data, (int) sb.len);
                sb.destroy();
                return res;
            }
            if (p->src[p->pos] == '\n') {
                sb.destroy();
                FakeluaThrowError((State *) p->s, "TOML parse error: unterminated string");
            }
        }
        char c = p->src[p->pos++];
        if (q == '"' && c == '\\') {
            if (p->pos >= p->len) { sb.destroy(); FakeluaThrowError((State *) p->s, "TOML parse error: unterminated escape"); }
            char e = p->src[p->pos++];
            if (e == 'n') sb.push_char('\n');
            else if (e == 'r') sb.push_char('\r');
            else if (e == 't') sb.push_char('\t');
            else if (e == 'b') sb.push_char('\b');
            else if (e == 'f') sb.push_char('\f');
            else if (e == '"') sb.push_char('"');
            else if (e == '\\') sb.push_char('\\');
            else if (e == '\n' || e == '\r' || e == ' ' || e == '\t') {
                if (multiline) {
                    while (p->pos < p->len && (p->src[p->pos] == ' ' || p->src[p->pos] == '\t' || p->src[p->pos] == '\r' || p->src[p->pos] == '\n')) p->pos++;
                }
            } else if (e == 'u' || e == 'U') {
                int nd = (e == 'u') ? 4 : 8;
                uint32_t cp = 0;
                for (int i = 0; i < nd && p->pos < p->len; ++i) {
                    char hc = p->src[p->pos++];
                    int hv = (hc >= '0' && hc <= '9') ? (hc - '0') : ((hc >= 'a' && hc <= 'f') ? (hc - 'a' + 10) : ((hc >= 'A' && hc <= 'F') ? (hc - 'A' + 10) : 0));
                    cp = (cp << 4) | (uint32_t) hv;
                }
                if (cp <= 0x7Fu) sb.push_char((char) cp);
                else if (cp <= 0x7FFu) { sb.push_char((char) (0xC0u | (cp >> 6))); sb.push_char((char) (0x80u | (cp & 0x3Fu))); }
                else if (cp <= 0xFFFFu) { sb.push_char((char) (0xE0u | (cp >> 12))); sb.push_char((char) (0x80u | ((cp >> 6) & 0x3Fu))); sb.push_char((char) (0x80u | (cp & 0x3Fu))); }
                else { sb.push_char((char) (0xF0u | (cp >> 18))); sb.push_char((char) (0x80u | ((cp >> 12) & 0x3Fu))); sb.push_char((char) (0x80u | ((cp >> 6) & 0x3Fu))); sb.push_char((char) (0x80u | (cp & 0x3Fu))); }
            } else {
                sb.push_char(e);
            }
        } else {
            sb.push_char(c);
        }
    }
    sb.destroy();
    FakeluaThrowError((State *) p->s, "TOML parse error: unterminated string");
    return flcc_nil();
}

static CVar fl_toml_parse_key_seg(FlTomlParser *p) {
    fl_toml_skip_ws(p);
    if (p->pos >= p->len) FakeluaThrowError((State *) p->s, "TOML parse error: expected key");
    if (p->src[p->pos] == '"' || p->src[p->pos] == '\'') return fl_toml_parse_string(p);
    int start = p->pos;
    while (p->pos < p->len) {
        char c = p->src[p->pos];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-') p->pos++;
        else break;
    }
    if (p->pos == start) FakeluaThrowError((State *) p->s, "TOML parse error: invalid bare key");
    return flcc_string(p->s, p->src + start, p->pos - start);
}

static CVar fl_toml_parse_value(FlTomlParser *p);

static CVar fl_toml_parse_value(FlTomlParser *p) {
    fl_toml_skip_ws(p);
    if (p->pos >= p->len) FakeluaThrowError((State *) p->s, "TOML parse error: expected value");
    char c = p->src[p->pos];
    if (c == '"' || c == '\'') return fl_toml_parse_string(p);
    if (c == '[') {
        p->depth++;
        if (p->depth > FL_TOML_MAX_DEPTH) FakeluaThrowError((State *) p->s, "TOML decode: nesting too deep");
        p->pos++;
        CVar arr = fl_table_new(p->s);
        int64_t idx = 1;
        while (true) {
            fl_toml_skip_ws_nl_comments(p);
            if (p->pos >= p->len) FakeluaThrowError((State *) p->s, "TOML parse error: unterminated array");
            if (p->src[p->pos] == ']') { p->pos++; break; }
            CVar elem = fl_toml_parse_value(p);
            fl_table_rawset(p->s, cvar_t(arr), flcc_int(idx++), elem);
            fl_toml_skip_ws_nl_comments(p);
            if (p->pos < p->len && p->src[p->pos] == ',') { p->pos++; continue; }
            if (p->pos < p->len && p->src[p->pos] == ']') { p->pos++; break; }
            FakeluaThrowError((State *) p->s, "TOML parse error: expected ',' or ']'");
        }
        p->depth--;
        return arr;
    }
    if (c == '{') {
        p->depth++;
        if (p->depth > FL_TOML_MAX_DEPTH) FakeluaThrowError((State *) p->s, "TOML decode: nesting too deep");
        p->pos++;
        CVar tbl = fl_table_new(p->s);
        fl_toml_skip_ws(p);
        if (p->pos < p->len && p->src[p->pos] == '}') { p->pos++; p->depth--; return tbl; }
        while (true) {
            fl_toml_skip_ws(p);
            CVar cur = tbl;
            CVar key = fl_toml_parse_key_seg(p);
            fl_toml_skip_ws(p);
            while (p->pos < p->len && p->src[p->pos] == '.') {
                p->pos++;
                CVar sub = fl_table_rawget(cvar_t(cur), key);
                if (sub.type_ != VAR_TABLE) {
                    sub = fl_table_new(p->s);
                    fl_table_rawset(p->s, cvar_t(cur), key, sub);
                }
                cur = sub;
                key = fl_toml_parse_key_seg(p);
                fl_toml_skip_ws(p);
            }
            if (p->pos >= p->len || p->src[p->pos] != '=') FakeluaThrowError((State *) p->s, "TOML parse error: expected '='");
            p->pos++;
            CVar val = fl_toml_parse_value(p);
            fl_table_rawset(p->s, cvar_t(cur), key, val);
            fl_toml_skip_ws(p);
            if (p->pos < p->len && p->src[p->pos] == ',') { p->pos++; continue; }
            if (p->pos < p->len && p->src[p->pos] == '}') { p->pos++; break; }
            FakeluaThrowError((State *) p->s, "TOML parse error: expected ',' or '}'");
        }
        p->depth--;
        return tbl;
    }
    int start = p->pos;
    while (p->pos < p->len) {
        char ch = p->src[p->pos];
        if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' || ch == '#' || ch == ',' || ch == ']' || ch == '}') break;
        p->pos++;
    }
    int tlen = p->pos - start;
    if (tlen == 0) FakeluaThrowError((State *) p->s, "TOML parse error: empty value");
    if (tlen == 4 && memcmp(p->src + start, "true", 4) == 0) return flcc_bool(true);
    if (tlen == 5 && memcmp(p->src + start, "false", 5) == 0) return flcc_bool(false);
    char buf[128];
    int bl = 0;
    bool has_dot_or_e = false;
    for (int i = 0; i < tlen && bl < 126; ++i) {
        char ch = p->src[start + i];
        if (ch == '_') continue;
        if (ch == '.' || ch == 'e' || ch == 'E') has_dot_or_e = true;
        buf[bl++] = ch;
    }
    buf[bl] = 0;
    if (bl >= 2 && buf[0] == '0' && (buf[1] == 'x' || buf[1] == 'X')) {
        return flcc_int((int64_t) strtoull(buf + 2, (char **) 0, 16));
    }
    if (bl >= 2 && buf[0] == '0' && (buf[1] == 'o' || buf[1] == 'O')) {
        return flcc_int((int64_t) strtoull(buf + 2, (char **) 0, 8));
    }
    if (bl >= 2 && buf[0] == '0' && (buf[1] == 'b' || buf[1] == 'B')) {
        int64_t acc = 0;
        for (int i = 2; i < bl; ++i) acc = (acc << 1) | (buf[i] == '1' ? 1 : 0);
        return flcc_int(acc);
    }
    if (!has_dot_or_e) {
        char *ep = (char *) 0;
        long long iv = strtoll(buf, &ep, 10);
        if (ep && *ep == 0 && ep != buf) return flcc_int((int64_t) iv);
    }
    char *fep = (char *) 0;
    double dv = strtod(buf, &fep);
    if (fep && *fep == 0 && fep != buf) return flcc_float(dv);
    return flcc_string(p->s, p->src + start, tlen);
}

static CVar fl_toml_decode(VarClosure *cl, CVar args_multi) {
    (void) cl;
    FakeluaState *s = g_active_state;
    int len = 0;
    const char *str = fl_check_str_arg(s, args_multi, 0, "toml.decode", &len);
    fl_toml_check_nesting(s, str, len);
    FlTomlParser p;
    p.s = s;
    p.src = str;
    p.len = len;
    p.pos = 0;
    p.depth = 0;
    CVar root = fl_table_new(s);
    CVar cur_tbl = root;
    while (true) {
        fl_toml_skip_ws_nl_comments(&p);
        if (p.pos >= p.len) break;
        if (p.src[p.pos] == '[') {
            bool is_aot = (p.pos + 1 < p.len && p.src[p.pos + 1] == '[');
            p.pos += is_aot ? 2 : 1;
            CVar target = root;
            CVar segs[64];
            int nseg = 0;
            while (nseg < 64) {
                segs[nseg++] = fl_toml_parse_key_seg(&p);
                fl_toml_skip_ws(&p);
                if (p.pos < p.len && p.src[p.pos] == '.') { p.pos++; continue; }
                break;
            }
            if (is_aot) {
                if (p.pos + 1 >= p.len || p.src[p.pos] != ']' || p.src[p.pos + 1] != ']') {
                    FakeluaThrowError((State *) s, "TOML parse error: expected ']]'");
                }
                p.pos += 2;
            } else {
                if (p.pos >= p.len || p.src[p.pos] != ']') {
                    FakeluaThrowError((State *) s, "TOML parse error: expected ']'");
                }
                p.pos++;
            }
            for (int i = 0; i < nseg - 1; ++i) {
                CVar nxt = fl_table_rawget(cvar_t(target), segs[i]);
                if (nxt.type_ != VAR_TABLE) {
                    nxt = fl_table_new(s);
                    fl_table_rawset(s, cvar_t(target), segs[i], nxt);
                } else {
                    int64_t alen = fl_table_rawlen(cvar_t(nxt));
                    if (alen > 0) {
                        CVar last = fl_table_rawget(cvar_t(nxt), flcc_int(alen));
                        if (last.type_ == VAR_TABLE) nxt = last;
                    }
                }
                target = nxt;
            }
            CVar last_key = segs[nseg - 1];
            if (is_aot) {
                CVar arr = fl_table_rawget(cvar_t(target), last_key);
                if (arr.type_ != VAR_TABLE) {
                    arr = fl_table_new(s);
                    fl_table_rawset(s, cvar_t(target), last_key, arr);
                }
                int64_t alen = fl_table_rawlen(cvar_t(arr));
                CVar item = fl_table_new(s);
                fl_table_rawset(s, cvar_t(arr), flcc_int(alen + 1), item);
                cur_tbl = item;
            } else {
                CVar sub = fl_table_rawget(cvar_t(target), last_key);
                if (sub.type_ != VAR_TABLE) {
                    sub = fl_table_new(s);
                    fl_table_rawset(s, cvar_t(target), last_key, sub);
                }
                cur_tbl = sub;
            }
            continue;
        }
        CVar target = cur_tbl;
        CVar key = fl_toml_parse_key_seg(&p);
        fl_toml_skip_ws(&p);
        while (p.pos < p.len && p.src[p.pos] == '.') {
            p.pos++;
            CVar sub = fl_table_rawget(cvar_t(target), key);
            if (sub.type_ != VAR_TABLE) {
                sub = fl_table_new(s);
                fl_table_rawset(s, cvar_t(target), key, sub);
            }
            target = sub;
            key = fl_toml_parse_key_seg(&p);
            fl_toml_skip_ws(&p);
        }
        if (p.pos >= p.len || p.src[p.pos] != '=') FakeluaThrowError((State *) s, "TOML parse error: expected '='");
        p.pos++;
        CVar val = fl_toml_parse_value(&p);
        fl_table_rawset(s, cvar_t(target), key, val);
    }
    return root;
}

bool fl_toml_is_array(VarTable *t) {
    int n = 0;
    FlKV *kvs = fl_collect_kvs(t, &n);
    if (n == 0) { free(kvs); return true; }
    bool ok = true;
    int64_t mx = 0;
    for (int i = 0; i < n; ++i) {
        if (kvs[i].key.type_ != VAR_INT || cvar_i(kvs[i].key) < 1) { ok = false; break; }
        if (cvar_i(kvs[i].key) > mx) mx = cvar_i(kvs[i].key);
    }
    if (ok && mx != (int64_t) n) ok = false;
    free(kvs);
    return ok;
}

static void fl_toml_append_key(StrBuf *sb, const char *k, int len) {
    bool bare = (len > 0);
    for (int i = 0; i < len; ++i) {
        char c = k[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) {
            bare = false;
            break;
        }
    }
    if (bare) { sb->append_n(k, (size_t) len); return; }
    fl_json_append_escaped_str(sb, k, len);
}

static void fl_toml_encode_inline(FakeluaState *s, CVar v, StrBuf *sb, int depth, VarTable **vis, int vcnt) {
    if (depth > FL_TOML_MAX_DEPTH) { sb->destroy(); FakeluaThrowError((State *) s, "TOML encode: nesting too deep"); }
    if (v.type_ == VAR_BOOL) { sb->append(cvar_b(v) ? "true" : "false"); return; }
    if (v.type_ == VAR_INT) { sb->append_int(cvar_i(v)); return; }
    if (v.type_ == VAR_FLOAT) {
        char buf[64];
        snprintf(buf, sizeof(buf), "%.17g", cvar_f(v));
        sb->append(buf);
        if (!strchr(buf, '.') && !strchr(buf, 'e') && !strchr(buf, 'E')) sb->append(".0");
        return;
    }
    if (v.type_ == VAR_STRING && cvar_s(v)) {
        { VarString *vs = cvar_s(v); fl_json_append_escaped_str(sb, vs->data_, (int) vs->size_); }
        return;
    }
    if (v.type_ == VAR_TABLE && cvar_t(v)) {
        VarTable *t = cvar_t(v);
        for (int i = 0; i < vcnt; ++i) if (vis[i] == t) { sb->destroy(); FakeluaThrowError((State *) s, "TOML encode: cyclic table"); }
        vis[vcnt] = t;
        int n = 0;
        FlKV *kvs = fl_collect_kvs(t, &n);
        if (fl_toml_is_array(t)) {
            fl_sort_kvs_by_int(kvs, n);
            sb->push_char('[');
            for (int i = 0; i < n; ++i) {
                if (i > 0) sb->append(", ");
                fl_toml_encode_inline(s, kvs[i].val, sb, depth + 1, vis, vcnt + 1);
            }
            sb->push_char(']');
        } else {
            fl_sort_kvs_by_key_str(s, kvs, n);
            sb->append("{ ");
            for (int i = 0; i < n; ++i) {
                if (i > 0) sb->append(", ");
                int kl = 0;
                const char *ks = fl_cvar_str_ptr(s, kvs[i].key, &kl);
                fl_toml_append_key(sb, ks, kl);
                sb->append(" = ");
                fl_toml_encode_inline(s, kvs[i].val, sb, depth + 1, vis, vcnt + 1);
            }
            sb->append(" }");
        }
        free(kvs);
    }
}

static void fl_toml_encode_section(FakeluaState *s, VarTable *t, const char *prefix, StrBuf *sb, int depth, VarTable **vis, int vcnt) {
    if (depth > FL_TOML_MAX_DEPTH) { sb->destroy(); FakeluaThrowError((State *) s, "TOML encode: nesting too deep"); }
    for (int i = 0; i < vcnt; ++i) if (vis[i] == t) { sb->destroy(); FakeluaThrowError((State *) s, "TOML encode: cyclic table"); }
    vis[vcnt] = t;
    int n = 0;
    FlKV *kvs = fl_collect_kvs(t, &n);
    fl_sort_kvs_by_key_str(s, kvs, n);
    for (int i = 0; i < n; ++i) {
        if (kvs[i].key.type_ != VAR_STRING) continue;
        CVar v = kvs[i].val;
        if (v.type_ == VAR_NIL || v.type_ == VAR_CLOSURE) continue;
        if (v.type_ == VAR_TABLE && cvar_t(v) && !fl_toml_is_array(cvar_t(v))) continue;
        int kl = 0;
        const char *ks = fl_cvar_str_ptr(s, kvs[i].key, &kl);
        fl_toml_append_key(sb, ks, kl);
        sb->append(" = ");
        fl_toml_encode_inline(s, v, sb, depth + 1, vis, vcnt + 1);
        sb->push_char('\n');
    }
    for (int i = 0; i < n; ++i) {
        if (kvs[i].key.type_ != VAR_STRING) continue;
        CVar v = kvs[i].val;
        if (v.type_ != VAR_TABLE || !cvar_t(v) || fl_toml_is_array(cvar_t(v))) continue;
        int kl = 0;
        const char *ks = fl_cvar_str_ptr(s, kvs[i].key, &kl);
        StrBuf full;
        full.init();
        if (prefix && prefix[0]) { full.append(prefix); full.push_char('.'); }
        fl_toml_append_key(&full, ks, kl);
        sb->append("\n[");
        sb->append_n(full.data, full.len);
        sb->append("]\n");
        fl_toml_encode_section(s, cvar_t(v), full.data, sb, depth + 1, vis, vcnt + 1);
        full.destroy();
    }
    free(kvs);
}

static CVar fl_toml_encode(VarClosure *cl, CVar args_multi) {
    (void) cl;
    FakeluaState *s = g_active_state;
    CVar a0 = flcc_arg(args_multi, 0);
    if (a0.type_ != VAR_TABLE || !cvar_t(a0)) return flcc_string(s, "", 0);
    StrBuf sb;
    sb.init();
    VarTable *vis[70];
    fl_toml_encode_section(s, cvar_t(a0), "", &sb, 0, vis, 0);
    CVar res = flcc_string(s, sb.data, (int) sb.len);
    sb.destroy();
    return res;
}

void fl_register_lib_toml(FakeluaState *s) {
    CVar t = fl_table_new(s);
    fl_table_set_fn(s, t, "decode", fl_toml_decode);
    fl_table_set_fn(s, t, "encode", fl_toml_encode);
    flcc_set_global(s, "toml", t);
}
