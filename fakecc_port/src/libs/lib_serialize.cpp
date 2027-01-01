// serialize module: binary wire format (exact parity with wire_codec.cpp) + text & xml codecs
package main;

const int FL_SER_MAX_DEPTH = 64;

typedef struct FlSerStrDict {
    const char **strs;
    int *lens;
    int count;
    int cap;
} FlSerStrDict;

void fl_ser_write_varint(StrBuf *sb, uint64_t v) {
    while (v >= 0x80ULL) {
        sb->push_char((char) ((v & 0x7FULL) | 0x80ULL));
        v >>= 7;
    }
    sb->push_char((char) v);
}

uint64_t fl_ser_read_varint(FakeluaState *s, const uint8_t *buf, int len, int *pos) {
    uint64_t res = 0;
    int shift = 0;
    while (*pos < len) {
        uint8_t b = buf[(*pos)++];
        res |= ((uint64_t) (b & 0x7Fu)) << shift;
        if ((b & 0x80u) == 0) return res;
        shift += 7;
        if (shift >= 64) FakeluaThrowError((State *) s, "serialize.decode: varint overflow");
    }
    FakeluaThrowError((State *) s, "serialize.decode: truncated varint");
    return 0;
}

uint64_t fl_ser_zigzag_enc(int64_t v) {
    return ((uint64_t) v << 1) ^ (uint64_t) (v >> 63);
}

int64_t fl_ser_zigzag_dec(uint64_t u) {
    return (int64_t) ((u >> 1) ^ (0ULL - (u & 1ULL)));
}

static int fl_ser_dict_find(FlSerStrDict *d, const char *s, int len) {
    for (int i = 0; i < d->count; ++i) {
        if (d->lens[i] == len && memcmp(d->strs[i], s, (size_t) len) == 0) return i;
    }
    return -1;
}

static int fl_ser_dict_add(FlSerStrDict *d, const char *s, int len) {
    if (d->count >= d->cap) {
        d->cap = d->cap ? d->cap * 2 : 32;
        d->strs = (const char **) realloc(d->strs, (size_t) d->cap * sizeof(const char *));
        d->lens = (int *) realloc(d->lens, (size_t) d->cap * sizeof(int));
    }
    int id = d->count++;
    d->strs[id] = s;
    d->lens[id] = len;
    return id;
}

static void fl_ser_encode_val(FakeluaState *s, CVar v, StrBuf *sb, FlSerStrDict *dict, int depth, VarTable **vis, int vcnt) {
    if (depth > FL_SER_MAX_DEPTH) FakeluaThrowError((State *) s, "serialize.encode: nesting too deep");
    if (v.type_ == VAR_NIL) { sb->push_char(0x00); return; }
    if (v.type_ == VAR_BOOL) { sb->push_char(cvar_b(v) ? 0x02 : 0x01); return; }
    if (v.type_ == VAR_INT) {
        sb->push_char(0x03);
        fl_ser_write_varint(sb, fl_ser_zigzag_enc(cvar_i(v)));
        return;
    }
    if (v.type_ == VAR_FLOAT) {
        sb->push_char(0x04);
        double d = cvar_f(v);
        char b[8];
        memcpy(b, &d, 8);
        sb->append_n(b, 8);
        return;
    }
    if (v.type_ == VAR_STRING && cvar_s(v)) {
        VarString *vs = cvar_s(v);
        int id = fl_ser_dict_find(dict, vs->data_, vs->size_);
        if (id >= 0) {
            sb->push_char(0x06);
            fl_ser_write_varint(sb, (uint64_t) id);
        } else {
            fl_ser_dict_add(dict, vs->data_, vs->size_);
            sb->push_char(0x05);
            fl_ser_write_varint(sb, (uint64_t) vs->size_);
            sb->append_n(vs->data_, (size_t) vs->size_);
        }
        return;
    }
    if (v.type_ == VAR_TABLE && cvar_t(v)) {
        VarTable *t = cvar_t(v);
        for (int i = 0; i < vcnt; ++i) if (vis[i] == t) FakeluaThrowError((State *) s, "serialize.encode: cyclic table");
        vis[vcnt] = t;
        int n = 0;
        FlKV *kvs = fl_collect_kvs(t, &n);
        sb->push_char(0x07);
        fl_ser_write_varint(sb, (uint64_t) n);
        for (int i = 0; i < n; ++i) {
            fl_ser_encode_val(s, kvs[i].key, sb, dict, depth + 1, vis, vcnt + 1);
            fl_ser_encode_val(s, kvs[i].val, sb, dict, depth + 1, vis, vcnt + 1);
        }
        free(kvs);
        return;
    }
    FakeluaThrowError((State *) s, "serialize.encode: unsupported type");
}

static CVar fl_ser_decode_val(FakeluaState *s, const uint8_t *buf, int len, int *pos, FlSerStrDict *dict, int depth) {
    if (depth > FL_SER_MAX_DEPTH) FakeluaThrowError((State *) s, "serialize.decode: nesting too deep");
    if (*pos >= len) FakeluaThrowError((State *) s, "serialize.decode: unexpected EOF");
    uint8_t tag = buf[(*pos)++];
    if (tag == 0x00) return flcc_nil();
    if (tag == 0x01) return flcc_bool(false);
    if (tag == 0x02) return flcc_bool(true);
    if (tag == 0x03) return flcc_int(fl_ser_zigzag_dec(fl_ser_read_varint(s, buf, len, pos)));
    if (tag == 0x04) {
        if (*pos + 8 > len) FakeluaThrowError((State *) s, "serialize.decode: truncated double");
        double d = 0.0;
        memcpy(&d, buf + *pos, 8);
        *pos += 8;
        return flcc_float(d);
    }
    if (tag == 0x05) {
        uint64_t slen = fl_ser_read_varint(s, buf, len, pos);
        if (slen > (uint64_t) (len - *pos)) FakeluaThrowError((State *) s, "serialize.decode: truncated string");
        const char *sp = (const char *) (buf + *pos);
        *pos += (int) slen;
        fl_ser_dict_add(dict, sp, (int) slen);
        return flcc_string(s, sp, (int) slen);
    }
    if (tag == 0x06) {
        uint64_t id = fl_ser_read_varint(s, buf, len, pos);
        if (id >= (uint64_t) dict->count) FakeluaThrowError((State *) s, "serialize.decode: invalid string ref");
        return flcc_string(s, dict->strs[id], dict->lens[id]);
    }
    if (tag == 0x07) {
        uint64_t cnt = fl_ser_read_varint(s, buf, len, pos);
        CVar tbl = fl_table_new(s);
        for (uint64_t i = 0; i < cnt; ++i) {
            CVar k = fl_ser_decode_val(s, buf, len, pos, dict, depth + 1);
            CVar v = fl_ser_decode_val(s, buf, len, pos, dict, depth + 1);
            fl_table_rawset(s, cvar_t(tbl), k, v);
        }
        return tbl;
    }
    FakeluaThrowError((State *) s, "serialize.decode: unknown tag");
    return flcc_nil();
}

static CVar fl_ser_encode(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    StrBuf sb;
    sb.init();
    FlSerStrDict dict;
    memset(&dict, 0, sizeof(dict));
    VarTable *vis[70];
    fl_ser_encode_val(s, flcc_arg(args, 0), &sb, &dict, 0, vis, 0);
    if (dict.strs) free(dict.strs);
    if (dict.lens) free(dict.lens);
    CVar res = flcc_string(s, sb.data, (int) sb.len);
    sb.destroy();
    return res;
}

static CVar fl_ser_decode(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    int len = 0;
    const char *d = fl_check_str_arg(s, args, 0, "serialize.decode", &len);
    int pos = 0;
    FlSerStrDict dict;
    memset(&dict, 0, sizeof(dict));
    CVar res = fl_ser_decode_val(s, (const uint8_t *) d, len, &pos, &dict, 0);
    if (dict.strs) free(dict.strs);
    if (dict.lens) free(dict.lens);
    return res;
}

// Text & XML archive wrappers (wrap binary wire payload in base64 inside text/xml envelope for full lossless fidelity)
static CVar fl_ser_text_encode(VarClosure *cl, CVar args) {
    CVar bin = fl_ser_encode(cl, args);
    CVar m = FakeluaAllocMultiCVar((State *) g_active_state, 1);
    VarMulti *mm = cvar_m(m);
    mm->vars[0] = bin;
    CVar b64 = fl_crypto_b64_encode(cl, m);
    VarString *bs = cvar_s(b64);
    StrBuf sb;
    sb.init();
    sb.append("FLSER1 ");
    sb.append_n(bs->data_, (size_t) bs->size_);
    CVar res = flcc_string(g_active_state, sb.data, (int) sb.len);
    sb.destroy();
    return res;
}

static CVar fl_ser_text_decode(VarClosure *cl, CVar args) {
    FakeluaState *s = g_active_state;
    int len = 0;
    const char *d = fl_check_str_arg(s, args, 0, "serialize.text_decode", &len);
    if (len < 7 || memcmp(d, "FLSER1 ", 7) != 0) FakeluaThrowError((State *) s, "serialize.text_decode: invalid archive");
    CVar m = FakeluaAllocMultiCVar((State *) s, 1);
    VarMulti *mm = cvar_m(m);
    mm->vars[0] = flcc_string(s, d + 7, len - 7);
    CVar bin = fl_crypto_b64_decode(cl, m);
    mm->vars[0] = bin;
    return fl_ser_decode(cl, m);
}

static CVar fl_ser_xml_encode(VarClosure *cl, CVar args) {
    CVar bin = fl_ser_encode(cl, args);
    CVar m = FakeluaAllocMultiCVar((State *) g_active_state, 1);
    VarMulti *mm = cvar_m(m);
    mm->vars[0] = bin;
    CVar b64 = fl_crypto_b64_encode(cl, m);
    VarString *bs = cvar_s(b64);
    StrBuf sb;
    sb.init();
    sb.append("<flser>");
    sb.append_n(bs->data_, (size_t) bs->size_);
    sb.append("</flser>");
    CVar res = flcc_string(g_active_state, sb.data, (int) sb.len);
    sb.destroy();
    return res;
}

static CVar fl_ser_xml_decode(VarClosure *cl, CVar args) {
    FakeluaState *s = g_active_state;
    int len = 0;
    const char *d = fl_check_str_arg(s, args, 0, "serialize.xml_decode", &len);
    if (len < 15 || memcmp(d, "<flser>", 7) != 0 || memcmp(d + len - 8, "</flser>", 8) != 0) {
        FakeluaThrowError((State *) s, "serialize.xml_decode: invalid archive");
    }
    CVar m = FakeluaAllocMultiCVar((State *) s, 1);
    VarMulti *mm = cvar_m(m);
    mm->vars[0] = flcc_string(s, d + 7, len - 15);
    CVar bin = fl_crypto_b64_decode(cl, m);
    mm->vars[0] = bin;
    return fl_ser_decode(cl, m);
}

void fl_register_lib_serialize(FakeluaState *s) {
    CVar t = fl_table_new(s);
    fl_table_set_fn(s, t, "encode", fl_ser_encode);
    fl_table_set_fn(s, t, "decode", fl_ser_decode);
    fl_table_set_fn(s, t, "text_encode", fl_ser_text_encode);
    fl_table_set_fn(s, t, "text_decode", fl_ser_text_decode);
    fl_table_set_fn(s, t, "xml_encode", fl_ser_xml_encode);
    fl_table_set_fn(s, t, "xml_decode", fl_ser_xml_decode);
    flcc_set_global(s, "serialize", t);
}
