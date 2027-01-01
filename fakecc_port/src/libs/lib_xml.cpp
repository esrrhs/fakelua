// xml module: xml.decode, xml.encode
package main;

const int FL_XML_MAX_DEPTH = 64;

typedef struct FlXmlParser {
    FakeluaState *s;
    const char *src;
    int len;
    int pos;
    int depth;
} FlXmlParser;

static void fl_xml_unescape_append(StrBuf *sb, const char *s, int len) {
    for (int i = 0; i < len; ++i) {
        if (s[i] == '&') {
            int semi = i + 1;
            while (semi < len && s[semi] != ';' && semi - i < 12) semi++;
            if (semi < len && s[semi] == ';') {
                int el = semi - (i + 1);
                const char *ep = s + i + 1;
                if (el == 3 && memcmp(ep, "amp", 3) == 0) { sb->push_char('&'); i = semi; continue; }
                if (el == 2 && memcmp(ep, "lt", 2) == 0) { sb->push_char('<'); i = semi; continue; }
                if (el == 2 && memcmp(ep, "gt", 2) == 0) { sb->push_char('>'); i = semi; continue; }
                if (el == 4 && memcmp(ep, "quot", 4) == 0) { sb->push_char('"'); i = semi; continue; }
                if (el == 4 && memcmp(ep, "apos", 4) == 0) { sb->push_char('\''); i = semi; continue; }
                if (el >= 2 && ep[0] == '#') {
                    char nb[16];
                    int cp = el - 1 < 15 ? el - 1 : 15;
                    memcpy(nb, ep + 1, (size_t) cp);
                    nb[cp] = 0;
                    uint32_t code = (nb[0] == 'x' || nb[0] == 'X') ? (uint32_t) strtoull(nb + 1, (char **) 0, 16) : (uint32_t) strtoull(nb, (char **) 0, 10);
                    if (code <= 0x7Fu) sb->push_char((char) code);
                    i = semi;
                    continue;
                }
            }
        }
        sb->push_char(s[i]);
    }
}

static void fl_xml_skip_ws(FlXmlParser *p) {
    while (p->pos < p->len && (p->src[p->pos] == ' ' || p->src[p->pos] == '\t' || p->src[p->pos] == '\r' || p->src[p->pos] == '\n')) p->pos++;
}

static bool fl_xml_is_name_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == ':' || c == '.';
}

static CVar fl_xml_parse_element(FlXmlParser *p) {
    p->depth++;
    if (p->depth > FL_XML_MAX_DEPTH) FakeluaThrowError((State *) p->s, "xml.decode: nesting too deep");
    if (p->pos >= p->len || p->src[p->pos] != '<') FakeluaThrowError((State *) p->s, "XML parse error: expected '<'");
    p->pos++;
    int tstart = p->pos;
    while (p->pos < p->len && fl_xml_is_name_char(p->src[p->pos])) p->pos++;
    int tlen = p->pos - tstart;
    if (tlen == 0) FakeluaThrowError((State *) p->s, "XML parse error: empty tag name");
    const char *tname = p->src + tstart;

    CVar tbl = fl_table_new(p->s);
    while (true) {
        fl_xml_skip_ws(p);
        if (p->pos >= p->len) FakeluaThrowError((State *) p->s, "XML parse error: unterminated start tag");
        if (p->src[p->pos] == '/' && p->pos + 1 < p->len && p->src[p->pos + 1] == '>') {
            p->pos += 2;
            p->depth--;
            return tbl;
        }
        if (p->src[p->pos] == '>') {
            p->pos++;
            break;
        }
        int as = p->pos;
        while (p->pos < p->len && fl_xml_is_name_char(p->src[p->pos])) p->pos++;
        int al = p->pos - as;
        if (al == 0) FakeluaThrowError((State *) p->s, "XML parse error: invalid attribute");
        fl_xml_skip_ws(p);
        if (p->pos >= p->len || p->src[p->pos] != '=') FakeluaThrowError((State *) p->s, "XML parse error: expected '='");
        p->pos++;
        fl_xml_skip_ws(p);
        if (p->pos >= p->len || (p->src[p->pos] != '"' && p->src[p->pos] != '\'')) FakeluaThrowError((State *) p->s, "XML parse error: expected quoted attr value");
        char q = p->src[p->pos++];
        int vs = p->pos;
        while (p->pos < p->len && p->src[p->pos] != q) p->pos++;
        if (p->pos >= p->len) FakeluaThrowError((State *) p->s, "XML parse error: unterminated attr value");
        StrBuf av;
        av.init();
        fl_xml_unescape_append(&av, p->src + vs, p->pos - vs);
        p->pos++;
        StrBuf ak;
        ak.init();
        ak.append("_attr_");
        ak.append_n(p->src + as, (size_t) al);
        fl_table_rawset(p->s, cvar_t(tbl), flcc_string(p->s, ak.data, (int) ak.len), flcc_string(p->s, av.data, (int) av.len));
        ak.destroy();
        av.destroy();
    }

    CVar counts = fl_table_new(p->s);
    StrBuf text_buf;
    text_buf.init();
    bool has_text = false;

    while (p->pos < p->len) {
        if (p->src[p->pos] == '<') {
            if (p->pos + 1 < p->len && p->src[p->pos + 1] == '/') {
                p->pos += 2;
                int cs = p->pos;
                while (p->pos < p->len && fl_xml_is_name_char(p->src[p->pos])) p->pos++;
                int cl = p->pos - cs;
                fl_xml_skip_ws(p);
                if (p->pos >= p->len || p->src[p->pos] != '>' || cl != tlen || memcmp(p->src + cs, tname, (size_t) tlen) != 0) {
                    text_buf.destroy();
                    FakeluaThrowError((State *) p->s, "XML parse error: mismatched closing tag");
                }
                p->pos++;
                if (has_text) {
                    fl_table_set_str(p->s, tbl, "_text", text_buf.data, (int) text_buf.len);
                }
                text_buf.destroy();
                p->depth--;
                return tbl;
            }
            if (p->pos + 3 < p->len && memcmp(p->src + p->pos, "<!--", 4) == 0) {
                p->pos += 4;
                while (p->pos + 2 < p->len && memcmp(p->src + p->pos, "-->", 3) != 0) p->pos++;
                p->pos = (p->pos + 2 < p->len) ? (p->pos + 3) : p->len;
                continue;
            }
            if (p->pos + 8 < p->len && memcmp(p->src + p->pos, "<![CDATA[", 9) == 0) {
                p->pos += 9;
                int cs = p->pos;
                while (p->pos + 2 < p->len && memcmp(p->src + p->pos, "]]>", 3) != 0) p->pos++;
                text_buf.append_n(p->src + cs, (size_t) (p->pos - cs));
                has_text = true;
                p->pos = (p->pos + 2 < p->len) ? (p->pos + 3) : p->len;
                continue;
            }
            if (p->pos + 1 < p->len && p->src[p->pos + 1] == '?') {
                p->pos += 2;
                while (p->pos + 1 < p->len && !(p->src[p->pos] == '?' && p->src[p->pos + 1] == '>')) p->pos++;
                p->pos = (p->pos + 1 < p->len) ? (p->pos + 2) : p->len;
                continue;
            }
            int cts = p->pos + 1;
            int cte = cts;
            while (cte < p->len && fl_xml_is_name_char(p->src[cte])) cte++;
            CVar ctag = flcc_string(p->s, p->src + cts, cte - cts);
            CVar child = fl_xml_parse_element(p);
            CVar prev_cnt = fl_table_rawget(cvar_t(counts), ctag);
            int64_t cnt = (prev_cnt.type_ == VAR_INT) ? cvar_i(prev_cnt) : 0;
            if (cnt == 0) {
                fl_table_rawset(p->s, cvar_t(tbl), ctag, child);
                fl_table_rawset(p->s, cvar_t(counts), ctag, flcc_int(1));
            } else if (cnt == 1) {
                CVar first = fl_table_rawget(cvar_t(tbl), ctag);
                CVar arr = fl_table_new(p->s);
                fl_table_rawset(p->s, cvar_t(arr), flcc_int(1), first);
                fl_table_rawset(p->s, cvar_t(arr), flcc_int(2), child);
                fl_table_rawset(p->s, cvar_t(tbl), ctag, arr);
                fl_table_rawset(p->s, cvar_t(counts), ctag, flcc_int(2));
            } else {
                CVar arr = fl_table_rawget(cvar_t(tbl), ctag);
                fl_table_rawset(p->s, cvar_t(arr), flcc_int(cnt + 1), child);
                fl_table_rawset(p->s, cvar_t(counts), ctag, flcc_int(cnt + 1));
            }
        } else {
            int ts = p->pos;
            while (p->pos < p->len && p->src[p->pos] != '<') p->pos++;
            if (p->pos > ts) {
                fl_xml_unescape_append(&text_buf, p->src + ts, p->pos - ts);
                has_text = true;
            }
        }
    }
    text_buf.destroy();
    FakeluaThrowError((State *) p->s, "XML parse error: unterminated element");
    return flcc_nil();
}

static CVar fl_xml_decode(VarClosure *cl, CVar args_multi) {
    (void) cl;
    FakeluaState *s = g_active_state;
    int len = 0;
    const char *str = fl_check_str_arg(s, args_multi, 0, "xml.decode", &len);
    FlXmlParser p;
    p.s = s;
    p.src = str;
    p.len = len;
    p.pos = 0;
    p.depth = 0;
    while (p.pos < p.len) {
        fl_xml_skip_ws(&p);
        if (p.pos >= p.len) return fl_table_new(s);
        if (p.src[p.pos] == '<' && p.pos + 1 < p.len && p.src[p.pos + 1] == '?') {
            p.pos += 2;
            while (p.pos + 1 < p.len && !(p.src[p.pos] == '?' && p.src[p.pos + 1] == '>')) p.pos++;
            p.pos = (p.pos + 1 < p.len) ? (p.pos + 2) : p.len;
            continue;
        }
        if (p.src[p.pos] == '<' && p.pos + 3 < p.len && memcmp(p.src + p.pos, "<!--", 4) == 0) {
            p.pos += 4;
            while (p.pos + 2 < p.len && memcmp(p.src + p.pos, "-->", 3) != 0) p.pos++;
            p.pos = (p.pos + 2 < p.len) ? (p.pos + 3) : p.len;
            continue;
        }
        if (p.src[p.pos] == '<' && p.pos + 1 < p.len && p.src[p.pos + 1] == '!') {
            while (p.pos < p.len && p.src[p.pos] != '>') p.pos++;
            if (p.pos < p.len) p.pos++;
            continue;
        }
        if (p.src[p.pos] == '<') return fl_xml_parse_element(&p);
        FakeluaThrowError((State *) s, "XML parse error: unexpected content before root element");
    }
    return fl_table_new(s);
}

static void fl_xml_escape_append(StrBuf *sb, const char *s, int len) {
    for (int i = 0; i < len; ++i) {
        char c = s[i];
        if (c == '&') sb->append("&amp;");
        else if (c == '<') sb->append("&lt;");
        else if (c == '>') sb->append("&gt;");
        else if (c == '"') sb->append("&quot;");
        else sb->push_char(c);
    }
}

static void fl_xml_encode_elem(FakeluaState *s, const char *tag, int tlen, CVar val, StrBuf *sb, int depth, VarTable **vis, int vcnt) {
    if (depth > FL_XML_MAX_DEPTH) { sb->destroy(); FakeluaThrowError((State *) s, "XML encode: nesting too deep"); }
    if (val.type_ != VAR_TABLE || !cvar_t(val)) {
        sb->push_char('<'); sb->append_n(tag, (size_t) tlen); sb->push_char('>');
        if (val.type_ != VAR_NIL) {
            int vl = 0; const char *vs = fl_cvar_str_ptr(s, val, &vl);
            fl_xml_escape_append(sb, vs, vl);
        }
        sb->append("</"); sb->append_n(tag, (size_t) tlen); sb->push_char('>');
        return;
    }
    VarTable *t = cvar_t(val);
    for (int i = 0; i < vcnt; ++i) if (vis[i] == t) { sb->destroy(); FakeluaThrowError((State *) s, "XML encode: cyclic table"); }
    vis[vcnt] = t;
    int n = 0;
    FlKV *kvs = fl_collect_kvs(t, &n);
    sb->push_char('<'); sb->append_n(tag, (size_t) tlen);
    for (int i = 0; i < n; ++i) {
        int kl = 0; const char *ks = fl_cvar_str_ptr(s, kvs[i].key, &kl);
        if (kl > 6 && memcmp(ks, "_attr_", 6) == 0) {
            sb->push_char(' ');
            sb->append_n(ks + 6, (size_t) (kl - 6));
            sb->append("=\"");
            int vl = 0; const char *vs = fl_cvar_str_ptr(s, kvs[i].val, &vl);
            fl_xml_escape_append(sb, vs, vl);
            sb->push_char('"');
        }
    }
    sb->push_char('>');
    for (int i = 0; i < n; ++i) {
        if (kvs[i].key.type_ == VAR_INT) {
            fl_xml_encode_elem(s, "item", 4, kvs[i].val, sb, depth + 1, vis, vcnt + 1);
            continue;
        }
        int kl = 0; const char *ks = fl_cvar_str_ptr(s, kvs[i].key, &kl);
        if (kl > 6 && memcmp(ks, "_attr_", 6) == 0) continue;
        if (kl == 5 && memcmp(ks, "_text", 5) == 0) {
            int vl = 0; const char *vs = fl_cvar_str_ptr(s, kvs[i].val, &vl);
            fl_xml_escape_append(sb, vs, vl);
            continue;
        }
        if (kvs[i].val.type_ == VAR_TABLE && cvar_t(kvs[i].val) && fl_toml_is_array(cvar_t(kvs[i].val))) {
            int an = 0;
            FlKV *akvs = fl_collect_kvs(cvar_t(kvs[i].val), &an);
            if (an > 0) {
                fl_sort_kvs_by_int(akvs, an);
                for (int j = 0; j < an; ++j) {
                    fl_xml_encode_elem(s, ks, kl, akvs[j].val, sb, depth + 1, vis, vcnt + 1);
                }
                free(akvs);
                continue;
            }
            free(akvs);
        }
        fl_xml_encode_elem(s, ks, kl, kvs[i].val, sb, depth + 1, vis, vcnt + 1);
    }
    free(kvs);
    sb->append("</"); sb->append_n(tag, (size_t) tlen); sb->push_char('>');
}

static CVar fl_xml_encode(VarClosure *cl, CVar args_multi) {
    (void) cl;
    FakeluaState *s = g_active_state;
    CVar a0 = flcc_arg(args_multi, 0);
    StrBuf sb;
    sb.init();
    VarTable *vis[70];
    if (a0.type_ == VAR_TABLE && cvar_t(a0)) {
        int n = 0;
        FlKV *kvs = fl_collect_kvs(cvar_t(a0), &n);
        if (n == 1 && kvs[0].key.type_ == VAR_STRING && cvar_s(kvs[0].key)) {
            { VarString *ks = cvar_s(kvs[0].key); fl_xml_encode_elem(s, ks->data_, (int) ks->size_, kvs[0].val, &sb, 0, vis, 0); }
        } else {
            fl_xml_encode_elem(s, "root", 4, a0, &sb, 0, vis, 0);
        }
        free(kvs);
    } else {
        fl_xml_encode_elem(s, "root", 4, a0, &sb, 0, vis, 0);
    }
    CVar res = flcc_string(s, sb.data, (int) sb.len);
    sb.destroy();
    return res;
}

void fl_register_lib_xml(FakeluaState *s) {
    CVar t = fl_table_new(s);
    fl_table_set_fn(s, t, "decode", fl_xml_decode);
    fl_table_set_fn(s, t, "encode", fl_xml_encode);
    flcc_set_global(s, "xml", t);
}
