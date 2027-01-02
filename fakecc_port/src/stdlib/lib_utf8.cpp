// Lua 5.4 utf8 standard library in FakeCC .cpp dialect.
package main;

// Decode one UTF-8 sequence starting at s[pos..len-1]. Returns bytes consumed (>0) or 0 on invalid.
static int fl_utf8_decode(const char *s, int pos, int len, uint32_t *out_cp, bool lax) {
    if (pos >= len) return 0;
    unsigned char b0 = (unsigned char) s[pos];
    if (b0 < 0x80u) {
        *out_cp = (uint32_t) b0;
        return 1;
    }
    if ((b0 & 0xE0u) == 0xC0u) {
        if (pos + 1 >= len) return 0;
        unsigned char b1 = (unsigned char) s[pos + 1];
        if ((b1 & 0xC0u) != 0x80u) return 0;
        uint32_t cp = ((uint32_t) (b0 & 0x1Fu) << 6) | (uint32_t) (b1 & 0x3Fu);
        if (cp < 0x80u) return 0;
        *out_cp = cp;
        return 2;
    }
    if ((b0 & 0xF0u) == 0xE0u) {
        if (pos + 2 >= len) return 0;
        unsigned char b1 = (unsigned char) s[pos + 1];
        unsigned char b2 = (unsigned char) s[pos + 2];
        if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u) return 0;
        uint32_t cp = ((uint32_t) (b0 & 0x0Fu) << 12) | ((uint32_t) (b1 & 0x3Fu) << 6) | (uint32_t) (b2 & 0x3Fu);
        if (cp < 0x800u) return 0;
        if (!lax && cp >= 0xD800u && cp <= 0xDFFFu) return 0;
        *out_cp = cp;
        return 3;
    }
    if ((b0 & 0xF8u) == 0xF0u) {
        if (pos + 3 >= len) return 0;
        unsigned char b1 = (unsigned char) s[pos + 1];
        unsigned char b2 = (unsigned char) s[pos + 2];
        unsigned char b3 = (unsigned char) s[pos + 3];
        if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u || (b3 & 0xC0u) != 0x80u) return 0;
        uint32_t cp = ((uint32_t) (b0 & 0x07u) << 18) | ((uint32_t) (b1 & 0x3Fu) << 12) |
                      ((uint32_t) (b2 & 0x3Fu) << 6) | (uint32_t) (b3 & 0x3Fu);
        if (cp < 0x10000u) return 0;
        if (!lax && cp > 0x10FFFFu) return 0;
        *out_cp = cp;
        return 4;
    }
    if (lax && (b0 & 0xFCu) == 0xF8u) {
        if (pos + 4 >= len) return 0;
        unsigned char b1 = (unsigned char) s[pos + 1], b2 = (unsigned char) s[pos + 2], b3 = (unsigned char) s[pos + 3], b4 = (unsigned char) s[pos + 4];
        if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u || (b3 & 0xC0u) != 0x80u || (b4 & 0xC0u) != 0x80u) return 0;
        uint32_t cp = ((uint32_t) (b0 & 0x03u) << 24) | ((uint32_t) (b1 & 0x3Fu) << 18) |
                      ((uint32_t) (b2 & 0x3Fu) << 12) | ((uint32_t) (b3 & 0x3Fu) << 6) | (uint32_t) (b4 & 0x3Fu);
        if (cp < 0x200000u) return 0;
        *out_cp = cp;
        return 5;
    }
    if (lax && (b0 & 0xFEu) == 0xFCu) {
        if (pos + 5 >= len) return 0;
        unsigned char b1 = (unsigned char) s[pos + 1], b2 = (unsigned char) s[pos + 2], b3 = (unsigned char) s[pos + 3], b4 = (unsigned char) s[pos + 4], b5 = (unsigned char) s[pos + 5];
        if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u || (b3 & 0xC0u) != 0x80u || (b4 & 0xC0u) != 0x80u || (b5 & 0xC0u) != 0x80u) return 0;
        uint32_t cp = ((uint32_t) (b0 & 0x01u) << 30) | ((uint32_t) (b1 & 0x3Fu) << 24) |
                      ((uint32_t) (b2 & 0x3Fu) << 18) | ((uint32_t) (b3 & 0x3Fu) << 12) |
                      ((uint32_t) (b4 & 0x3Fu) << 6) | (uint32_t) (b5 & 0x3Fu);
        if (cp < 0x4000000u) return 0;
        *out_cp = cp;
        return 6;
    }
    return 0;
}

static void fl_utf8_encode(StrBuf *sb, uint32_t cp) {
    if (cp < 0x80u) {
        sb->push_char((char) cp);
    } else if (cp < 0x800u) {
        sb->push_char((char) (0xC0u | (cp >> 6)));
        sb->push_char((char) (0x80u | (cp & 0x3Fu)));
    } else if (cp < 0x10000u) {
        sb->push_char((char) (0xE0u | (cp >> 12)));
        sb->push_char((char) (0x80u | ((cp >> 6) & 0x3Fu)));
        sb->push_char((char) (0x80u | (cp & 0x3Fu)));
    } else if (cp < 0x200000u) {
        sb->push_char((char) (0xF0u | (cp >> 18)));
        sb->push_char((char) (0x80u | ((cp >> 12) & 0x3Fu)));
        sb->push_char((char) (0x80u | ((cp >> 6) & 0x3Fu)));
        sb->push_char((char) (0x80u | (cp & 0x3Fu)));
    } else if (cp < 0x4000000u) {
        sb->push_char((char) (0xF8u | (cp >> 24)));
        sb->push_char((char) (0x80u | ((cp >> 18) & 0x3Fu)));
        sb->push_char((char) (0x80u | ((cp >> 12) & 0x3Fu)));
        sb->push_char((char) (0x80u | ((cp >> 6) & 0x3Fu)));
        sb->push_char((char) (0x80u | (cp & 0x3Fu)));
    } else {
        sb->push_char((char) (0xFCu | (cp >> 30)));
        sb->push_char((char) (0x80u | ((cp >> 24) & 0x3Fu)));
        sb->push_char((char) (0x80u | ((cp >> 18) & 0x3Fu)));
        sb->push_char((char) (0x80u | ((cp >> 12) & 0x3Fu)));
        sb->push_char((char) (0x80u | ((cp >> 6) & 0x3Fu)));
        sb->push_char((char) (0x80u | (cp & 0x3Fu)));
    }
}

static CVar fl_utf8_char(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    int n = m ? (int) m->count : 0;
    StrBuf sb;
    sb.init();
    for (int i = 0; i < n; ++i) {
        int64_t cp = fl_m_int(s, m->vars[i], "utf8.char");
        if (cp < 0 || cp > 0x10FFFFLL || (cp >= 0xD800LL && cp <= 0xDFFFLL)) {
            sb.destroy();
            FakeluaThrowError((State *) s, "bad argument to 'utf8.char' (value out of range)");
        }
        fl_utf8_encode(&sb, (uint32_t) cp);
    }
    CVar res = flcc_string(s, sb.data, (int) sb.len);
    sb.destroy();
    return res;
}

static CVar fl_utf8_len(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument #1 to 'utf8.len' (string expected)");
    CVar a0 = m->vars[0];
    if (a0.type_ == VAR_INT) { char nb[64]; int n = snprintf(nb, sizeof(nb), "%lld", (long long) cvar_i(a0)); a0 = flcc_string(s, nb, n); }
    else if (a0.type_ == VAR_FLOAT) { char nb[64]; int n = snprintf(nb, sizeof(nb), "%.14g", cvar_f(a0)); a0 = flcc_string(s, nb, n); }
    if (a0.type_ != VAR_STRING || !cvar_s(a0)) {
        FakeluaThrowError((State *) s, "bad argument #1 to 'utf8.len' (string expected)");
    }
    VarString *vs = cvar_s(a0);
    int slen = vs->size_;
    int64_t i = (m->count >= 2 && m->vars[1].type_ != VAR_NIL) ? fl_m_int(s, m->vars[1], "utf8.len") : 1;
    int64_t j = (m->count >= 3 && m->vars[2].type_ != VAR_NIL) ? fl_m_int(s, m->vars[2], "utf8.len") : slen;
    bool lax = (m->count >= 4) ? fl_is_truthy(m->vars[3]) : false;
    if (i < 0) i = slen + i + 1;
    if (j < 0) j = slen + j + 1;
    if (i < 1 || i > slen + 1) FakeluaThrowError((State *) s, "bad argument #2 to 'utf8.len' (initial position out of bounds)");
    if (j > slen) FakeluaThrowError((State *) s, "bad argument #3 to 'utf8.len' (final position out of bounds)");
    int pos = (int) (i - 1);
    int end = (int) j;
    int64_t cnt = 0;
    while (pos < end) {
        uint32_t cp = 0;
        int adv = fl_utf8_decode(vs->data_, pos, end, &cp, lax);
        if (adv == 0) {
            CVar res = FakeluaAllocMultiCVar((State *) s, 2);
            cvar_m(res)->vars[0] = flcc_nil();
            cvar_m(res)->vars[1] = flcc_int((int64_t) pos + 1);
            return res;
        }
        pos += adv;
        cnt++;
    }
    return flcc_int(cnt);
}

static VarString *fl_utf8_check_str(FakeluaState *s, CVar v, const char *fn) {
    if (v.type_ == VAR_INT || v.type_ == VAR_FLOAT) v = fl_value_to_string(s, v);
    if (v.type_ != VAR_STRING || !cvar_s(v)) {
        char msg[128];
        snprintf(msg, sizeof(msg), "bad argument #1 to '%s' (string expected)", fn);
        FakeluaThrowError((State *) s, msg);
    }
    return cvar_s(v);
}

static CVar fl_utf8_codepoint(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument #1 to 'utf8.codepoint' (string expected)");
    VarString *vs = fl_utf8_check_str(s, m->vars[0], "utf8.codepoint");
    int slen = vs->size_;
    int64_t i = (m->count >= 2 && m->vars[1].type_ != VAR_NIL) ? fl_m_int(s, m->vars[1], "utf8.codepoint") : 1;
    int64_t j = (m->count >= 3 && m->vars[2].type_ != VAR_NIL) ? fl_m_int(s, m->vars[2], "utf8.codepoint") : i;
    bool lax = (m->count >= 4) ? fl_is_truthy(m->vars[3]) : false;
    if (i < 0) i = slen + i + 1;
    if (j < 0) j = slen + j + 1;
    if (i < 1) FakeluaThrowError((State *) s, "out of bounds");
    if (j > slen) FakeluaThrowError((State *) s, "out of bounds");
    if (i > j) return FakeluaAllocMultiCVar((State *) s, 0);

    int pos = (int) (i - 1);
    int end = (int) j;
    int cap = 16;
    int cnt = 0;
    uint32_t *cps = (uint32_t *) malloc((size_t) cap * sizeof(uint32_t));
    while (pos < end) {
        uint32_t cp = 0;
        int adv = fl_utf8_decode(vs->data_, pos, slen, &cp, lax);
        if (adv == 0) {
            free(cps);
            FakeluaThrowError((State *) s, "invalid UTF-8 code");
        }
        if (cnt >= cap) {
            cap *= 2;
            cps = (uint32_t *) realloc(cps, (size_t) cap * sizeof(uint32_t));
        }
        cps[cnt++] = cp;
        pos += adv;
    }
    CVar res = FakeluaAllocMultiCVar((State *) s, cnt);
    for (int k = 0; k < cnt; ++k) cvar_m(res)->vars[k] = flcc_int((int64_t) cps[k]);
    free(cps);
    return res;
}

static bool fl_utf8_iscont(unsigned char c) {
    return (c & 0xC0u) == 0x80u;
}

static CVar fl_utf8_offset(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 2) FakeluaThrowError((State *) s, "bad argument to 'utf8.offset'");
    VarString *vs = fl_utf8_check_str(s, m->vars[0], "utf8.offset");
    int slen = vs->size_;
    int64_t n = fl_m_int(s, m->vars[1], "utf8.offset");
    int64_t posi = (m->count >= 3 && m->vars[2].type_ != VAR_NIL) ? fl_m_int(s, m->vars[2], "utf8.offset") : (n >= 0 ? 1 : (int64_t) slen + 1);
    if (posi < 0) {
        if (posi < -(int64_t) slen) FakeluaThrowError((State *) s, "position out of range");
        posi = (int64_t) slen + posi + 1;
    }
    if (posi < 1 || posi > (int64_t) slen + 1) FakeluaThrowError((State *) s, "position out of range");
    int pos = (int) (posi - 1);
    if (n == 0) {
        while (pos > 0 && fl_utf8_iscont((unsigned char) vs->data_[pos])) pos--;
        return flcc_int((int64_t) pos + 1);
    }
    if (pos < slen && fl_utf8_iscont((unsigned char) vs->data_[pos])) {
        FakeluaThrowError((State *) s, "initial position is a continuation byte");
    }
    if (n < 0) {
        while (n < 0 && pos > 0) {
            pos--;
            while (pos > 0 && fl_utf8_iscont((unsigned char) vs->data_[pos])) pos--;
            n++;
        }
        return n == 0 ? flcc_int((int64_t) pos + 1) : flcc_nil();
    } else {
        n--;
        while (n > 0 && pos < slen) {
            pos++;
            while (pos < slen && fl_utf8_iscont((unsigned char) vs->data_[pos])) pos++;
            n--;
        }
        return n == 0 ? flcc_int((int64_t) pos + 1) : flcc_nil();
    }
}

static CVar fl_utf8_codes_iter_ex(FakeluaState *s, VarMulti *m, bool lax) {
    if (!m || m->count < 2 || m->vars[0].type_ != VAR_STRING || !cvar_s(m->vars[0])) return flcc_nil();
    VarString *vs = cvar_s(m->vars[0]);
    int pos = 0;
    if (m->vars[1].type_ == VAR_INT) {
        int prev = (int) cvar_i(m->vars[1]) - 1;
        uint32_t dummy = 0;
        int adv = fl_utf8_decode(vs->data_, prev, vs->size_, &dummy, lax);
        pos = prev + (adv > 0 ? adv : 1);
    }
    if (pos >= vs->size_) return flcc_nil();
    uint32_t cp = 0;
    int adv = fl_utf8_decode(vs->data_, pos, vs->size_, &cp, lax);
    if (adv == 0) FakeluaThrowError((State *) s, "invalid UTF-8 code");
    CVar res = FakeluaAllocMultiCVar((State *) s, 2);
    cvar_m(res)->vars[0] = flcc_int((int64_t) pos + 1);
    cvar_m(res)->vars[1] = flcc_int((int64_t) cp);
    return res;
}
static CVar fl_utf8_codes_iter(VarClosure *cl, CVar args) { (void) cl; return fl_utf8_codes_iter_ex(g_active_state, cvar_m(args), false); }
static CVar fl_utf8_codes_iter_lax(VarClosure *cl, CVar args) { (void) cl; return fl_utf8_codes_iter_ex(g_active_state, cvar_m(args), true); }

static CVar fl_utf8_codes(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument #1 to 'utf8.codes' (string expected)");
    VarString *vs = fl_utf8_check_str(s, m->vars[0], "utf8.codes");
    bool lax = (m->count >= 2 && fl_is_truthy(m->vars[1]));
    CVar res = FakeluaAllocMultiCVar((State *) s, 3);
    cvar_m(res)->vars[0] = fl_make_native_iter_closure(s, lax ? fl_utf8_codes_iter_lax : fl_utf8_codes_iter);
    cvar_m(res)->vars[1] = flcc_string(s, vs->data_, vs->size_);
    cvar_m(res)->vars[2] = flcc_nil();
    return res;
}

void fl_register_lib_utf8(FakeluaState *s) {
    CVar t = fl_table_new(s);
    VarTable *ut = cvar_t(t);
    fl_table_rawset(s, ut, fl_make_cstr(s, "char"), fl_make_native_closure(s, fl_utf8_char));
    fl_table_rawset(s, ut, fl_make_cstr(s, "len"), fl_make_native_closure(s, fl_utf8_len));
    fl_table_rawset(s, ut, fl_make_cstr(s, "codepoint"), fl_make_native_closure(s, fl_utf8_codepoint));
    fl_table_rawset(s, ut, fl_make_cstr(s, "offset"), fl_make_native_closure(s, fl_utf8_offset));
    fl_table_rawset(s, ut, fl_make_cstr(s, "codes"), fl_make_native_closure(s, fl_utf8_codes));
    const char pat[15] = { '[', 0, '-', 0x7f, 0xc2, '-', 0xfd, ']', '[', 0x80, '-', 0xbf, ']', '*', 0 };
    fl_table_rawset(s, ut, fl_make_cstr(s, "charpattern"), flcc_string(s, pat, 14));
    flcc_set_global(s, "utf8", t);
}
