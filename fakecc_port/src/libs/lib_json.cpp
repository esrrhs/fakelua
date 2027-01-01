// json module: json.decode, json.encode, json.encode_array
package main;

const int FL_JSON_MAX_DEPTH = 64;
const int FL_JSON_SHAPE_OBJECT = 0;
const int FL_JSON_SHAPE_ARRAY = 1;
const int FL_JSON_SHAPE_HOLE = 2;

typedef struct FlJsonParser {
    FakeluaState *s;
    const char *src;
    int len;
    int pos;
    int depth;
} FlJsonParser;

static void fl_json_skip_ws(FlJsonParser *p) {
    while (p->pos < p->len) {
        char c = p->src[p->pos];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') p->pos++;
        else break;
    }
}

static int fl_json_hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void fl_json_append_utf8(StrBuf *sb, uint32_t cp) {
    if (cp <= 0x7Fu) {
        sb->push_char((char) cp);
    } else if (cp <= 0x7FFu) {
        sb->push_char((char) (0xC0u | (cp >> 6)));
        sb->push_char((char) (0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0xFFFFu) {
        sb->push_char((char) (0xE0u | (cp >> 12)));
        sb->push_char((char) (0x80u | ((cp >> 6) & 0x3Fu)));
        sb->push_char((char) (0x80u | (cp & 0x3Fu)));
    } else {
        sb->push_char((char) (0xF0u | (cp >> 18)));
        sb->push_char((char) (0x80u | ((cp >> 12) & 0x3Fu)));
        sb->push_char((char) (0x80u | ((cp >> 6) & 0x3Fu)));
        sb->push_char((char) (0x80u | (cp & 0x3Fu)));
    }
}

static CVar fl_json_parse_string(FlJsonParser *p) {
    if (p->pos >= p->len || p->src[p->pos] != '"') {
        FakeluaThrowError((State *) p->s, "JSON parse error: expected string");
    }
    p->pos++;
    StrBuf sb;
    sb.init();
    while (p->pos < p->len) {
        unsigned char c = (unsigned char) p->src[p->pos++];
        if (c == '"') {
            CVar res = flcc_string(p->s, sb.data, (int) sb.len);
            sb.destroy();
            return res;
        }
        if (c < 0x20) {
            sb.destroy();
            FakeluaThrowError((State *) p->s, "JSON parse error: unescaped control character");
        }
        if (c == '\\') {
            if (p->pos >= p->len) {
                sb.destroy();
                FakeluaThrowError((State *) p->s, "JSON parse error: unterminated escape");
            }
            char esc = p->src[p->pos++];
            if (esc == '"') sb.push_char('"');
            else if (esc == '\\') sb.push_char('\\');
            else if (esc == '/') sb.push_char('/');
            else if (esc == 'b') sb.push_char('\b');
            else if (esc == 'f') sb.push_char('\f');
            else if (esc == 'n') sb.push_char('\n');
            else if (esc == 'r') sb.push_char('\r');
            else if (esc == 't') sb.push_char('\t');
            else if (esc == 'u') {
                if (p->pos + 4 > p->len) {
                    sb.destroy();
                    FakeluaThrowError((State *) p->s, "JSON parse error: invalid unicode escape");
                }
                uint32_t u = 0;
                for (int i = 0; i < 4; ++i) {
                    int h = fl_json_hex_val(p->src[p->pos++]);
                    if (h < 0) {
                        sb.destroy();
                        FakeluaThrowError((State *) p->s, "JSON parse error: invalid hex in unicode escape");
                    }
                    u = (u << 4) | (uint32_t) h;
                }
                if (u >= 0xD800u && u <= 0xDBFFu && p->pos + 6 <= p->len && p->src[p->pos] == '\\' && p->src[p->pos + 1] == 'u') {
                    p->pos += 2;
                    uint32_t u2 = 0;
                    for (int i = 0; i < 4; ++i) {
                        int h = fl_json_hex_val(p->src[p->pos++]);
                        if (h < 0) {
                            sb.destroy();
                            FakeluaThrowError((State *) p->s, "JSON parse error: invalid surrogate");
                        }
                        u2 = (u2 << 4) | (uint32_t) h;
                    }
                    if (u2 >= 0xDC00u && u2 <= 0xDFFFu) {
                        u = 0x10000u + (((u - 0xD800u) << 10) | (u2 - 0xDC00u));
                    }
                }
                fl_json_append_utf8(&sb, u);
            } else {
                sb.destroy();
                FakeluaThrowError((State *) p->s, "JSON parse error: invalid escape character");
            }
        } else {
            sb.push_char((char) c);
        }
    }
    sb.destroy();
    FakeluaThrowError((State *) p->s, "JSON parse error: unterminated string");
    return flcc_nil();
}

static CVar fl_json_parse_value(FlJsonParser *p);

static CVar fl_json_parse_number(FlJsonParser *p) {
    int start = p->pos;
    bool is_float = false;
    if (p->pos < p->len && p->src[p->pos] == '-') p->pos++;
    if (p->pos >= p->len) FakeluaThrowError((State *) p->s, "JSON parse error: invalid number");
    if (p->src[p->pos] == '0') {
        p->pos++;
    } else if (p->src[p->pos] >= '1' && p->src[p->pos] <= '9') {
        while (p->pos < p->len && p->src[p->pos] >= '0' && p->src[p->pos] <= '9') p->pos++;
    } else {
        FakeluaThrowError((State *) p->s, "JSON parse error: invalid number");
    }
    if (p->pos < p->len && p->src[p->pos] == '.') {
        is_float = true;
        p->pos++;
        if (p->pos >= p->len || p->src[p->pos] < '0' || p->src[p->pos] > '9') {
            FakeluaThrowError((State *) p->s, "JSON parse error: invalid fraction");
        }
        while (p->pos < p->len && p->src[p->pos] >= '0' && p->src[p->pos] <= '9') p->pos++;
    }
    if (p->pos < p->len && (p->src[p->pos] == 'e' || p->src[p->pos] == 'E')) {
        is_float = true;
        p->pos++;
        if (p->pos < p->len && (p->src[p->pos] == '+' || p->src[p->pos] == '-')) p->pos++;
        if (p->pos >= p->len || p->src[p->pos] < '0' || p->src[p->pos] > '9') {
            FakeluaThrowError((State *) p->s, "JSON parse error: invalid exponent");
        }
        while (p->pos < p->len && p->src[p->pos] >= '0' && p->src[p->pos] <= '9') p->pos++;
    }
    int nlen = p->pos - start;
    char buf[128];
    if (nlen >= 127) {
        char *tmp = (char *) malloc((size_t) nlen + 1);
        memcpy(tmp, p->src + start, (size_t) nlen);
        tmp[nlen] = 0;
        double dv = strtod(tmp, (char **) 0);
        free(tmp);
        return flcc_float(dv);
    }
    memcpy(buf, p->src + start, (size_t) nlen);
    buf[nlen] = 0;
    if (!is_float) {
        if (buf[0] != '-') {
            char *ep = (char *) 0;
            unsigned long long uv = strtoull(buf, &ep, 10);
            if (uv <= 9223372036854775807ULL) return flcc_int((int64_t) uv);
            return flcc_float((double) uv);
        }
        char *ep = (char *) 0;
        long long iv = strtoll(buf, &ep, 10);
        return flcc_int((int64_t) iv);
    }
    return flcc_float(strtod(buf, (char **) 0));
}

static CVar fl_json_parse_value(FlJsonParser *p) {
    fl_json_skip_ws(p);
    if (p->pos >= p->len) FakeluaThrowError((State *) p->s, "JSON parse error: unexpected end of input");
    char c = p->src[p->pos];
    if (c == 'n') {
        if (p->pos + 4 <= p->len && memcmp(p->src + p->pos, "null", 4) == 0) {
            p->pos += 4;
            return flcc_nil();
        }
        FakeluaThrowError((State *) p->s, "JSON parse error: invalid token");
    }
    if (c == 't') {
        if (p->pos + 4 <= p->len && memcmp(p->src + p->pos, "true", 4) == 0) {
            p->pos += 4;
            return flcc_bool(true);
        }
        FakeluaThrowError((State *) p->s, "JSON parse error: invalid token");
    }
    if (c == 'f') {
        if (p->pos + 5 <= p->len && memcmp(p->src + p->pos, "false", 5) == 0) {
            p->pos += 5;
            return flcc_bool(false);
        }
        FakeluaThrowError((State *) p->s, "JSON parse error: invalid token");
    }
    if (c == '"') return fl_json_parse_string(p);
    if (c == '-' || (c >= '0' && c <= '9')) return fl_json_parse_number(p);
    if (c == '[') {
        p->depth++;
        if (p->depth > FL_JSON_MAX_DEPTH) FakeluaThrowError((State *) p->s, "JSON parse error: nesting too deep");
        p->pos++;
        CVar tbl = fl_table_new(p->s);
        fl_json_skip_ws(p);
        if (p->pos < p->len && p->src[p->pos] == ']') {
            p->pos++;
            p->depth--;
            return tbl;
        }
        int64_t idx = 1;
        while (true) {
            CVar elem = fl_json_parse_value(p);
            fl_table_rawset(p->s, cvar_t(tbl), flcc_int(idx++), elem);
            fl_json_skip_ws(p);
            if (p->pos >= p->len) FakeluaThrowError((State *) p->s, "JSON parse error: unterminated array");
            if (p->src[p->pos] == ']') {
                p->pos++;
                break;
            }
            if (p->src[p->pos] != ',') FakeluaThrowError((State *) p->s, "JSON parse error: expected ',' or ']'");
            p->pos++;
        }
        p->depth--;
        return tbl;
    }
    if (c == '{') {
        p->depth++;
        if (p->depth > FL_JSON_MAX_DEPTH) FakeluaThrowError((State *) p->s, "JSON parse error: nesting too deep");
        p->pos++;
        CVar tbl = fl_table_new(p->s);
        fl_json_skip_ws(p);
        if (p->pos < p->len && p->src[p->pos] == '}') {
            p->pos++;
            p->depth--;
            return tbl;
        }
        while (true) {
            fl_json_skip_ws(p);
            CVar key = fl_json_parse_string(p);
            fl_json_skip_ws(p);
            if (p->pos >= p->len || p->src[p->pos] != ':') FakeluaThrowError((State *) p->s, "JSON parse error: expected ':'");
            p->pos++;
            CVar val = fl_json_parse_value(p);
            fl_table_rawset(p->s, cvar_t(tbl), key, val);
            fl_json_skip_ws(p);
            if (p->pos >= p->len) FakeluaThrowError((State *) p->s, "JSON parse error: unterminated object");
            if (p->src[p->pos] == '}') {
                p->pos++;
                break;
            }
            if (p->src[p->pos] != ',') FakeluaThrowError((State *) p->s, "JSON parse error: expected ',' or '}'");
            p->pos++;
        }
        p->depth--;
        return tbl;
    }
    FakeluaThrowError((State *) p->s, "JSON parse error: unexpected character");
    return flcc_nil();
}

void fl_json_append_escaped_str(StrBuf *sb, const char *s, int len) {
    sb->push_char('"');
    for (int i = 0; i < len; ++i) {
        unsigned char c = (unsigned char) s[i];
        if (c == '"') sb->append("\\\"");
        else if (c == '\\') sb->append("\\\\");
        else if (c == '\b') sb->append("\\b");
        else if (c == '\f') sb->append("\\f");
        else if (c == '\n') sb->append("\\n");
        else if (c == '\r') sb->append("\\r");
        else if (c == '\t') sb->append("\\t");
        else if (c < 0x20) {
            char esc[8];
            snprintf(esc, sizeof(esc), "\\u%04x", (unsigned int) c);
            sb->append(esc);
        } else {
            sb->push_char((char) c);
        }
    }
    sb->push_char('"');
}

static int fl_json_check_array_shape(FlKV *kvs, int n, int64_t *out_max, int64_t *out_hole) {
    *out_max = 0;
    *out_hole = 0;
    if (n == 0) return FL_JSON_SHAPE_ARRAY;
    int64_t max_idx = 0;
    for (int i = 0; i < n; ++i) {
        if (kvs[i].key.type_ != VAR_INT) return FL_JSON_SHAPE_OBJECT;
        int64_t k = cvar_i(kvs[i].key);
        if (k > max_idx) max_idx = k;
    }
    *out_max = max_idx;
    bool *seen = (bool *) calloc((size_t) (n + 2), sizeof(bool));
    bool has_non_pos = false;
    for (int i = 0; i < n; ++i) {
        int64_t k = cvar_i(kvs[i].key);
        if (k >= 1 && k <= n + 1) seen[k] = true;
        else if (k < 1) has_non_pos = true;
    }
    int64_t first_missing = 1;
    for (int i = 1; i < n + 2; ++i) {
        if (!seen[i]) { first_missing = i; break; }
    }
    free(seen);
    if (!has_non_pos && max_idx == (int64_t) n && first_missing > (int64_t) n) {
        return FL_JSON_SHAPE_ARRAY;
    }
    *out_hole = first_missing;
    return FL_JSON_SHAPE_HOLE;
}

static void fl_json_encode_val(FakeluaState *s, CVar v, StrBuf *sb, int depth, VarTable **visited, int vis_cnt, bool force_array) {
    if (depth > FL_JSON_MAX_DEPTH) {
        sb->destroy();
        FakeluaThrowError((State *) s, "JSON encode: nesting too deep");
    }
    if (v.type_ == VAR_NIL) {
        sb->append("null");
        return;
    }
    if (v.type_ == VAR_BOOL) {
        sb->append(cvar_b(v) ? "true" : "false");
        return;
    }
    if (v.type_ == VAR_INT) {
        sb->append_int(cvar_i(v));
        return;
    }
    if (v.type_ == VAR_FLOAT) {
        double d = cvar_f(v);
        if (d != d || d == 1.0 / 0.0 || d == -1.0 / 0.0) {
            sb->append("null");
            return;
        }
        char buf[64];
        snprintf(buf, sizeof(buf), "%.17g", d);
        sb->append(buf);
        return;
    }
    if (v.type_ == VAR_STRING && cvar_s(v)) {
        { VarString *vs = cvar_s(v); fl_json_append_escaped_str(sb, vs->data_, (int) vs->size_); }
        return;
    }
    if (v.type_ == VAR_TABLE) {
        VarTable *t = cvar_t(v);
        if (!t) { sb->append("null"); return; }
        for (int i = 0; i < vis_cnt; ++i) {
            if (visited[i] == t) {
                sb->destroy();
                FakeluaThrowError((State *) s, "JSON encode: cyclic table");
            }
        }
        visited[vis_cnt] = t;
        int n = 0;
        FlKV *kvs = fl_collect_kvs(t, &n);
        int64_t max_idx = 0;
        int64_t hole_at = 0;
        int shape = fl_json_check_array_shape(kvs, n, &max_idx, &hole_at);
        if (shape == FL_JSON_SHAPE_HOLE) {
            free(kvs);
            sb->destroy();
            char msg[256];
            snprintf(msg, sizeof(msg), "JSON encode: array table has a hole at index %lld (%d entries, max index %lld); nil in an array is not encodable",
                     (long long) hole_at, n, (long long) max_idx);
            FakeluaThrowError((State *) s, msg);
        }
        if (force_array && shape != FL_JSON_SHAPE_ARRAY) {
            free(kvs);
            sb->destroy();
            FakeluaThrowError((State *) s, "JSON encode_array: expected array table");
        }
        if (shape == FL_JSON_SHAPE_ARRAY) {
            fl_sort_kvs_by_int(kvs, n);
            sb->push_char('[');
            for (int i = 0; i < n; ++i) {
                if (i > 0) sb->push_char(',');
                fl_json_encode_val(s, kvs[i].val, sb, depth + 1, visited, vis_cnt + 1, false);
            }
            sb->push_char(']');
        } else {
            sb->push_char('{');
            for (int i = 0; i < n; ++i) {
                if (i > 0) sb->push_char(',');
                CVar k = kvs[i].key;
                if (k.type_ == VAR_STRING && cvar_s(k)) {
                    { VarString *ks = cvar_s(k); fl_json_append_escaped_str(sb, ks->data_, (int) ks->size_); }
                } else if (k.type_ == VAR_INT) {
                    char kb[64];
                    int kn = snprintf(kb, sizeof(kb), "%lld", (long long) cvar_i(k));
                    fl_json_append_escaped_str(sb, kb, kn);
                } else if (k.type_ == VAR_FLOAT) {
                    char kb[64];
                    int kn = snprintf(kb, sizeof(kb), "%.17g", cvar_f(k));
                    fl_json_append_escaped_str(sb, kb, kn);
                } else if (k.type_ == VAR_BOOL) {
                    const char *bs = cvar_b(k) ? "true" : "false";
                    fl_json_append_escaped_str(sb, bs, (int) strlen(bs));
                } else {
                    free(kvs);
                    sb->destroy();
                    FakeluaThrowError((State *) s, "JSON encode: unsupported object key type");
                }
                sb->push_char(':');
                fl_json_encode_val(s, kvs[i].val, sb, depth + 1, visited, vis_cnt + 1, false);
            }
            sb->push_char('}');
        }
        free(kvs);
        return;
    }
    sb->destroy();
    FakeluaThrowError((State *) s, "JSON encode: unsupported value type");
}

static CVar fl_json_decode(VarClosure *cl, CVar args_multi) {
    (void) cl;
    FakeluaState *s = g_active_state;
    int len = 0;
    const char *str = fl_check_str_arg(s, args_multi, 0, "json.decode", &len);
    FlJsonParser p;
    p.s = s;
    p.src = str;
    p.len = len;
    p.pos = 0;
    p.depth = 0;
    CVar val = fl_json_parse_value(&p);
    fl_json_skip_ws(&p);
    if (p.pos != p.len) FakeluaThrowError((State *) s, "JSON parse error: trailing characters");
    return val;
}

static CVar fl_json_encode(VarClosure *cl, CVar args_multi) {
    (void) cl;
    FakeluaState *s = g_active_state;
    CVar a0 = flcc_arg(args_multi, 0);
    StrBuf sb;
    sb.init();
    VarTable *visited[70];
    fl_json_encode_val(s, a0, &sb, 0, visited, 0, false);
    CVar res = flcc_string(s, sb.data, (int) sb.len);
    sb.destroy();
    return res;
}

static CVar fl_json_encode_array(VarClosure *cl, CVar args_multi) {
    (void) cl;
    FakeluaState *s = g_active_state;
    CVar a0 = flcc_arg(args_multi, 0);
    if (a0.type_ != VAR_TABLE) FakeluaThrowError((State *) s, "bad argument #1 to 'json.encode_array' (table expected)");
    StrBuf sb;
    sb.init();
    VarTable *visited[70];
    fl_json_encode_val(s, a0, &sb, 0, visited, 0, true);
    CVar res = flcc_string(s, sb.data, (int) sb.len);
    sb.destroy();
    return res;
}

void fl_register_lib_json(FakeluaState *s) {
    CVar t = fl_table_new(s);
    fl_table_set_fn(s, t, "decode", fl_json_decode);
    fl_table_set_fn(s, t, "encode", fl_json_encode);
    fl_table_set_fn(s, t, "encode_array", fl_json_encode_array);
    flcc_set_global(s, "json", t);
}
