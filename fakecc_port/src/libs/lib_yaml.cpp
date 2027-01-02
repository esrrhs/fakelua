// yaml module: yaml.decode, yaml.encode
package main;

const int FL_YAML_MAX_DEPTH = 64;

typedef struct FlYamlLine {
    int indent;
    const char *text;
    int len;
} FlYamlLine;

typedef struct FlYamlParser {
    FakeluaState *s;
    FlYamlLine *lines;
    int nlines;
    int cur;
    int depth;
} FlYamlParser;

static CVar fl_yaml_parse_scalar(FakeluaState *s, const char *str, int len) {
    // Strip trailing comment
    int end = len;
    if (len > 0 && str[0] != '"' && str[0] != '\'') {
        for (int i = 0; i < len; ++i) {
            if (str[i] == '#' && (i == 0 || str[i - 1] == ' ' || str[i - 1] == '\t')) { end = i; break; }
        }
    }
    while (end > 0 && (str[end - 1] == ' ' || str[end - 1] == '\t' || str[end - 1] == '\r')) end--;
    int start = 0;
    while (start < end && (str[start] == ' ' || str[start] == '\t')) start++;
    const char *p = str + start;
    int l = end - start;
    if (l == 0) return flcc_nil();
    if ((l == 4 && memcmp(p, "null", 4) == 0) || (l == 1 && p[0] == '~')) return flcc_nil();
    if (l == 4 && memcmp(p, "true", 4) == 0) return flcc_bool(true);
    if (l == 5 && memcmp(p, "false", 5) == 0) return flcc_bool(false);
    if (l >= 2 && p[0] == '"' && p[l - 1] == '"') {
        StrBuf sb;
        sb.init();
        for (int i = 1; i < l - 1; ++i) {
            if (p[i] == '\\' && i + 1 < l - 1) {
                char e = p[++i];
                if (e == 'n') sb.push_char('\n');
                else if (e == 'r') sb.push_char('\r');
                else if (e == 't') sb.push_char('\t');
                else if (e == '"') sb.push_char('"');
                else if (e == '\\') sb.push_char('\\');
                else sb.push_char(e);
            } else {
                sb.push_char(p[i]);
            }
        }
        CVar r = flcc_string(s, sb.data, (int) sb.len);
        sb.destroy();
        return r;
    }
    if (l >= 2 && p[0] == '\'' && p[l - 1] == '\'') {
        StrBuf sb;
        sb.init();
        for (int i = 1; i < l - 1; ++i) {
            if (p[i] == '\'' && i + 1 < l - 1 && p[i + 1] == '\'') { sb.push_char('\''); i++; }
            else sb.push_char(p[i]);
        }
        CVar r = flcc_string(s, sb.data, (int) sb.len);
        sb.destroy();
        return r;
    }
    if (l >= 2 && ((p[0] == '[' && p[l - 1] == ']') || (p[0] == '{' && p[l - 1] == '}'))) {
        // Inline JSON-compatible flow collection
        FlJsonParser jp;
        jp.s = s; jp.src = p; jp.len = l; jp.pos = 0; jp.depth = 0;
        if (p[0] == '[') {
            CVar arr = fl_table_new(s);
            int idx = 1;
            int pos = 1;
            while (pos < l - 1) {
                while (pos < l - 1 && (p[pos] == ' ' || p[pos] == '\t')) pos++;
                if (pos >= l - 1) break;
                int st = pos;
                int bd = 0;
                bool inq = false;
                char qc = 0;
                while (pos < l - 1) {
                    char ch = p[pos];
                    if (inq) { if (ch == '\\') pos++; else if (ch == qc) inq = false; }
                    else {
                        if (ch == '"' || ch == '\'') { inq = true; qc = ch; }
                        else if (ch == '[' || ch == '{') bd++;
                        else if (ch == ']' || ch == '}') bd--;
                        else if (ch == ',' && bd == 0) break;
                    }
                    pos++;
                }
                fl_table_rawset(s, cvar_t(arr), flcc_int(idx++), fl_yaml_parse_scalar(s, p + st, pos - st));
                if (pos < l - 1 && p[pos] == ',') pos++;
            }
            return arr;
        } else {
            CVar obj = fl_table_new(s);
            int pos = 1;
            while (pos < l - 1) {
                while (pos < l - 1 && (p[pos] == ' ' || p[pos] == '\t')) pos++;
                if (pos >= l - 1) break;
                int st = pos;
                int bd = 0;
                bool inq = false;
                char qc = 0;
                while (pos < l - 1) {
                    char ch = p[pos];
                    if (inq) { if (ch == '\\') pos++; else if (ch == qc) inq = false; }
                    else {
                        if (ch == '"' || ch == '\'') { inq = true; qc = ch; }
                        else if (ch == '[' || ch == '{') bd++;
                        else if (ch == ']' || ch == '}') bd--;
                        else if (ch == ',' && bd == 0) break;
                    }
                    pos++;
                }
                int colon = -1;
                for (int k = st; k < pos; ++k) { if (p[k] == ':') { colon = k; break; } }
                if (colon > st) {
                    CVar kv = fl_yaml_parse_scalar(s, p + st, colon - st);
                    CVar vv = fl_yaml_parse_scalar(s, p + colon + 1, pos - (colon + 1));
                    fl_table_rawset(s, cvar_t(obj), kv, vv);
                }
                if (pos < l - 1 && p[pos] == ',') pos++;
            }
            return obj;
        }
    }
    if (l > 18) {
        bool all_dig = true;
        int si = (p[0] == '-' || p[0] == '+') ? 1 : 0;
        for (int i = si; i < l; ++i) if (p[i] < '0' || p[i] > '9') { all_dig = false; break; }
        if (all_dig && l - si > 18) return flcc_string(s, p, l);
    }
    return fl_parse_scalar_val(s, p, l);
}

static int fl_yaml_find_colon(const char *t, int len) {
    bool inq = false;
    char qc = 0;
    for (int i = 0; i < len; ++i) {
        char c = t[i];
        if (inq) { if (c == '\\') i++; else if (c == qc) inq = false; continue; }
        if (c == '"' || c == '\'') { inq = true; qc = c; continue; }
        if (c == ':' && (i + 1 == len || t[i + 1] == ' ' || t[i + 1] == '\t')) return i;
    }
    return -1;
}

static CVar fl_yaml_parse_block(FlYamlParser *p, int min_indent);

static CVar fl_yaml_parse_block(FlYamlParser *p, int min_indent) {
    p->depth++;
    if (p->depth > FL_YAML_MAX_DEPTH) FakeluaThrowError((State *) p->s, "YAML decode: nesting too deep");
    if (p->cur >= p->nlines) { p->depth--; return flcc_nil(); }
    int base_indent = p->lines[p->cur].indent;
    if (base_indent < min_indent) { p->depth--; return flcc_nil(); }

    bool is_seq = (p->lines[p->cur].len >= 1 && p->lines[p->cur].text[0] == '-' &&
                   (p->lines[p->cur].len == 1 || p->lines[p->cur].text[1] == ' ' || p->lines[p->cur].text[1] == '\t'));
    if (is_seq) {
        CVar arr = fl_table_new(p->s);
        int64_t idx = 1;
        while (p->cur < p->nlines && p->lines[p->cur].indent == base_indent) {
            FlYamlLine ln = p->lines[p->cur];
            if (!(ln.len >= 1 && ln.text[0] == '-' && (ln.len == 1 || ln.text[1] == ' ' || ln.text[1] == '\t'))) break;
            int rest_off = 1;
            while (rest_off < ln.len && (ln.text[rest_off] == ' ' || ln.text[rest_off] == '\t')) rest_off++;
            p->cur++;
            if (rest_off >= ln.len) {
                CVar item = (p->cur < p->nlines && p->lines[p->cur].indent > base_indent) ? fl_yaml_parse_block(p, base_indent + 1) : flcc_nil();
                fl_table_rawset(p->s, cvar_t(arr), flcc_int(idx++), item);
            } else {
                const char *rtxt = ln.text + rest_off;
                int rlen = ln.len - rest_off;
                int col = fl_yaml_find_colon(rtxt, rlen);
                if (col > 0) {
                    CVar item = fl_table_new(p->s);
                    CVar k = fl_yaml_parse_scalar(p->s, rtxt, col);
                    int voff = col + 1;
                    while (voff < rlen && (rtxt[voff] == ' ' || rtxt[voff] == '\t')) voff++;
                    CVar v = (voff < rlen) ? fl_yaml_parse_scalar(p->s, rtxt + voff, rlen - voff) : fl_yaml_parse_block(p, base_indent + 1);
                    fl_table_rawset(p->s, cvar_t(item), k, v);
                    while (p->cur < p->nlines && p->lines[p->cur].indent > base_indent) {
                        FlYamlLine sl = p->lines[p->cur];
                        int sc = fl_yaml_find_colon(sl.text, sl.len);
                        if (sc <= 0) break;
                        p->cur++;
                        CVar sk = fl_yaml_parse_scalar(p->s, sl.text, sc);
                        int svoff = sc + 1;
                        while (svoff < sl.len && (sl.text[svoff] == ' ' || sl.text[svoff] == '\t')) svoff++;
                        CVar sv = (svoff < sl.len) ? fl_yaml_parse_scalar(p->s, sl.text + svoff, sl.len - svoff) : fl_yaml_parse_block(p, sl.indent + 1);
                        fl_table_rawset(p->s, cvar_t(item), sk, sv);
                    }
                    fl_table_rawset(p->s, cvar_t(arr), flcc_int(idx++), item);
                } else {
                    fl_table_rawset(p->s, cvar_t(arr), flcc_int(idx++), fl_yaml_parse_scalar(p->s, rtxt, rlen));
                }
            }
        }
        p->depth--;
        return arr;
    }

    int first_col = fl_yaml_find_colon(p->lines[p->cur].text, p->lines[p->cur].len);
    if (first_col <= 0) {
        FlYamlLine ln = p->lines[p->cur++];
        p->depth--;
        return fl_yaml_parse_scalar(p->s, ln.text, ln.len);
    }

    CVar obj = fl_table_new(p->s);
    while (p->cur < p->nlines && p->lines[p->cur].indent == base_indent) {
        FlYamlLine ln = p->lines[p->cur];
        int col = fl_yaml_find_colon(ln.text, ln.len);
        if (col <= 0) break;
        p->cur++;
        CVar k = fl_yaml_parse_scalar(p->s, ln.text, col);
        int voff = col + 1;
        while (voff < ln.len && (ln.text[voff] == ' ' || ln.text[voff] == '\t')) voff++;
        if (voff < ln.len && (ln.text[voff] == '|' || ln.text[voff] == '>')) {
            char style = ln.text[voff];
            StrBuf mb;
            mb.init();
            int block_indent = -1;
            while (p->cur < p->nlines && p->lines[p->cur].indent > base_indent) {
                if (block_indent < 0) block_indent = p->lines[p->cur].indent;
                if (mb.len > 0) mb.push_char(style == '>' ? ' ' : '\n');
                mb.append_n(p->lines[p->cur].text, (size_t) p->lines[p->cur].len);
                p->cur++;
            }
            if (style == '|' && mb.len > 0) mb.push_char('\n');
            fl_table_rawset(p->s, cvar_t(obj), k, flcc_string(p->s, mb.data, (int) mb.len));
            mb.destroy();
        } else if (voff < ln.len) {
            fl_table_rawset(p->s, cvar_t(obj), k, fl_yaml_parse_scalar(p->s, ln.text + voff, ln.len - voff));
        } else {
            CVar child = (p->cur < p->nlines && p->lines[p->cur].indent > base_indent)
                             ? fl_yaml_parse_block(p, base_indent + 1)
                             : ((p->cur < p->nlines && p->lines[p->cur].indent == base_indent && p->lines[p->cur].len > 0 && p->lines[p->cur].text[0] == '-')
                                    ? fl_yaml_parse_block(p, base_indent)
                                    : flcc_nil());
            fl_table_rawset(p->s, cvar_t(obj), k, child);
        }
    }
    p->depth--;
    return obj;
}

static CVar fl_yaml_decode(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    int len = 0;
    const char *str = fl_check_str_arg(s, args, 0, "yaml.decode", &len);
    int cap = 64;
    int nlines = 0;
    FlYamlLine *lines = (FlYamlLine *) malloc((size_t) cap * sizeof(FlYamlLine));
    int pos = 0;
    while (pos < len) {
        int ls = pos;
        while (pos < len && str[pos] != '\n') pos++;
        int le = pos;
        if (pos < len && str[pos] == '\n') pos++;
        if (le > ls && str[le - 1] == '\r') le--;
        int ind = 0;
        while (ls + ind < le && str[ls + ind] == ' ') ind++;
        int ts = ls + ind;
        if (ts >= le || str[ts] == '#') continue;
        if (le - ts == 3 && (memcmp(str + ts, "---", 3) == 0 || memcmp(str + ts, "...", 3) == 0)) continue;
        if (nlines >= cap) { cap *= 2; lines = (FlYamlLine *) realloc(lines, (size_t) cap * sizeof(FlYamlLine)); }
        lines[nlines].indent = ind;
        lines[nlines].text = str + ts;
        lines[nlines].len = le - ts;
        nlines++;
    }
    if (nlines == 0) { free(lines); return flcc_nil(); }
    FlYamlParser p;
    p.s = s; p.lines = lines; p.nlines = nlines; p.cur = 0; p.depth = 0;
    CVar res = fl_yaml_parse_block(&p, 0);
    free(lines);
    return res;
}

static void fl_yaml_emit_indent(StrBuf *sb, int n) {
    for (int i = 0; i < n; ++i) sb->push_char(' ');
}

static void fl_yaml_encode_val(FakeluaState *s, CVar v, StrBuf *sb, int indent, int depth, VarTable **vis, int vcnt) {
    if (depth > FL_YAML_MAX_DEPTH) { sb->destroy(); FakeluaThrowError((State *) s, "YAML encode: nesting too deep"); }
    if (v.type_ == VAR_NIL) { sb->append("null"); return; }
    if (v.type_ == VAR_BOOL) { sb->append(cvar_b(v) ? "true" : "false"); return; }
    if (v.type_ == VAR_INT) { sb->append_int(cvar_i(v)); return; }
    if (v.type_ == VAR_FLOAT) {
        double dv = cvar_f(v);
        if (dv != dv || dv - dv != 0.0) { sb->append("null"); return; }
        char buf[64];
        snprintf(buf, sizeof(buf), "%.17g", dv);
        sb->append(buf);
        return;
    }
    if (v.type_ == VAR_CLOSURE) {
        sb->destroy();
        FakeluaThrowError((State *) s, "YAML encode: unsupported type");
    }
    if (v.type_ == VAR_STRING && cvar_s(v)) {
        VarString *vs = cvar_s(v);
        bool quote = (vs->size_ == 0);
        for (int i = 0; i < vs->size_; ++i) {
            char c = vs->data_[i];
            if (c == ':' || c == '#' || c == '\n' || c == '"' || c == '\'' || c == '[' || c == ']' || c == '{' || c == '}') { quote = true; break; }
        }
        if (quote) fl_json_append_escaped_str(sb, vs->data_, (int) vs->size_);
        else sb->append_n(vs->data_, (size_t) vs->size_);
        return;
    }
    if (v.type_ == VAR_TABLE && cvar_t(v)) {
        VarTable *t = cvar_t(v);
        for (int i = 0; i < vcnt; ++i) if (vis[i] == t) { sb->destroy(); FakeluaThrowError((State *) s, "YAML encode: cyclic table"); }
        vis[vcnt] = t;
        int n = 0;
        FlKV *kvs = fl_collect_kvs(t, &n);
        if (n == 0) { sb->append("[]"); free(kvs); return; }
        if (fl_toml_is_array(t)) {
            fl_sort_kvs_by_int(kvs, n);
            for (int i = 0; i < n; ++i) {
                if (i > 0) { sb->push_char('\n'); fl_yaml_emit_indent(sb, indent); }
                sb->append("- ");
                if (kvs[i].val.type_ == VAR_TABLE && cvar_t(kvs[i].val)) {
                    sb->push_char('\n');
                    fl_yaml_emit_indent(sb, indent + 2);
                    fl_yaml_encode_val(s, kvs[i].val, sb, indent + 2, depth + 1, vis, vcnt + 1);
                } else {
                    fl_yaml_encode_val(s, kvs[i].val, sb, indent + 2, depth + 1, vis, vcnt + 1);
                }
            }
        } else {
            fl_sort_kvs_by_key_str(s, kvs, n);
            for (int i = 0; i < n; ++i) {
                if (i > 0) { sb->push_char('\n'); fl_yaml_emit_indent(sb, indent); }
                int kl = 0; const char *ks = fl_cvar_str_ptr(s, kvs[i].key, &kl);
                sb->append_n(ks, (size_t) kl);
                sb->push_char(':');
                if (kvs[i].val.type_ == VAR_TABLE && cvar_t(kvs[i].val)) {
                    sb->push_char('\n');
                    fl_yaml_emit_indent(sb, indent + 2);
                    fl_yaml_encode_val(s, kvs[i].val, sb, indent + 2, depth + 1, vis, vcnt + 1);
                } else {
                    sb->push_char(' ');
                    fl_yaml_encode_val(s, kvs[i].val, sb, indent + 2, depth + 1, vis, vcnt + 1);
                }
            }
        }
        free(kvs);
    }
}

static CVar fl_yaml_encode(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    StrBuf sb;
    sb.init();
    VarTable *vis[70];
    fl_yaml_encode_val(s, flcc_arg(args, 0), &sb, 0, 0, vis, 0);
    CVar res = flcc_string(s, sb.data, (int) sb.len);
    sb.destroy();
    return res;
}

void fl_register_lib_yaml(FakeluaState *s) {
    CVar t = fl_table_new(s);
    fl_table_set_fn(s, t, "decode", fl_yaml_decode);
    fl_table_set_fn(s, t, "encode", fl_yaml_encode);
    flcc_set_global(s, "yaml", t);
}
