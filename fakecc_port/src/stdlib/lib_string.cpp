// Lua 5.4 string standard library (full pattern engine, format, pack/unpack/packsize)
// in FakeCC .cpp dialect.
package main;

// ===== ASCII ctype helpers (locale-independent, zero preprocessor) =====
static bool fl_ch_alpha(unsigned char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
static bool fl_ch_lower(unsigned char c) { return c >= 'a' && c <= 'z'; }
static bool fl_ch_upper(unsigned char c) { return c >= 'A' && c <= 'Z'; }
static bool fl_ch_digit(unsigned char c) { return c >= '0' && c <= '9'; }
static bool fl_ch_alnum(unsigned char c) { return fl_ch_alpha(c) || fl_ch_digit(c); }
static bool fl_ch_xdigit(unsigned char c) { return fl_ch_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
static bool fl_ch_space(unsigned char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }
static bool fl_ch_cntrl(unsigned char c) { return c < 32 || c == 127; }
static bool fl_ch_graph(unsigned char c) { return c > 32 && c < 127; }
static bool fl_ch_punct(unsigned char c) { return fl_ch_graph(c) && !fl_ch_alnum(c); }

static VarString *fl_check_str(FakeluaState *s, CVar v, const char *fn) {
    if (v.type_ == VAR_STRING && cvar_s(v)) return cvar_s(v);
    if (v.type_ == VAR_INT || v.type_ == VAR_FLOAT) {
        CVar sv = fl_value_to_string(s, v);
        return cvar_s(sv);
    }
    char msg[128];
    snprintf(msg, sizeof(msg), "bad argument to 'string.%s' (string expected)", fn);
    FakeluaThrowError((State *) s, msg);
    return (VarString *) 0;
}

static int64_t fl_check_int(FakeluaState *s, CVar v, const char *fn) {
    return fl_m_int(s, v, fn);
}

static int64_t fl_posrelat(int64_t pos, int64_t len) {
    if (pos >= 0) return pos;
    if (-pos > len) return 0;
    return len + pos + 1;
}

// ===== Basic string functions =====

static CVar fl_str_len(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument #1 to 'string.len'");
    VarString *vs = fl_check_str(s, m->vars[0], "len");
    return flcc_int((int64_t) vs->size_);
}

static CVar fl_str_lower(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument #1 to 'string.lower'");
    VarString *vs = fl_check_str(s, m->vars[0], "lower");
    CVar res = flcc_string(s, vs->data_, vs->size_);
    VarString *out = cvar_s(res);
    for (int i = 0; i < out->size_; ++i) {
        unsigned char c = (unsigned char) out->data_[i];
        if (c >= 'A' && c <= 'Z') out->data_[i] = (char) (c + 32);
    }
    out->hash_ = fl_hash_bytes(out->data_, out->size_);
    return res;
}

static CVar fl_str_upper(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument #1 to 'string.upper'");
    VarString *vs = fl_check_str(s, m->vars[0], "upper");
    CVar res = flcc_string(s, vs->data_, vs->size_);
    VarString *out = cvar_s(res);
    for (int i = 0; i < out->size_; ++i) {
        unsigned char c = (unsigned char) out->data_[i];
        if (c >= 'a' && c <= 'z') out->data_[i] = (char) (c - 32);
    }
    out->hash_ = fl_hash_bytes(out->data_, out->size_);
    return res;
}

static CVar fl_str_reverse(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument #1 to 'string.reverse'");
    VarString *vs = fl_check_str(s, m->vars[0], "reverse");
    CVar res = flcc_string(s, vs->data_, vs->size_);
    VarString *out = cvar_s(res);
    for (int i = 0; i < out->size_; ++i) {
        out->data_[i] = vs->data_[out->size_ - 1 - i];
    }
    out->hash_ = fl_hash_bytes(out->data_, out->size_);
    return res;
}

static CVar fl_str_rep(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 2) FakeluaThrowError((State *) s, "bad argument to 'string.rep'");
    VarString *vs = fl_check_str(s, m->vars[0], "rep");
    int64_t n = fl_check_int(s, m->vars[1], "rep");
    const char *sep = "";
    int sep_len = 0;
    if (m->count >= 3 && m->vars[2].type_ != VAR_NIL) {
        VarString *sv = fl_check_str(s, m->vars[2], "rep");
        sep = sv->data_;
        sep_len = sv->size_;
    }
    if (n <= 0 || (vs->size_ == 0 && sep_len == 0)) return flcc_string(s, "", 0);
    if ((vs->size_ > 0 || sep_len > 0) && (n > 67108864LL || (int64_t) vs->size_ * n + (int64_t) sep_len * (n - 1) > 67108864LL)) {
        FakeluaThrowError((State *) s, "resulting string too large");
    }
    StrBuf sb;
    sb.init();
    for (int64_t i = 0; i < n; ++i) {
        if (i > 0 && sep_len > 0) sb.append_n(sep, (size_t) sep_len);
        sb.append_n(vs->data_, (size_t) vs->size_);
    }
    CVar res = flcc_string(s, sb.data, (int) sb.len);
    sb.destroy();
    return res;
}

static CVar fl_str_byte(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument #1 to 'string.byte'");
    VarString *vs = fl_check_str(s, m->vars[0], "byte");
    int64_t i = (m->count >= 2 && m->vars[1].type_ != VAR_NIL) ? fl_m_int(s, m->vars[1], "string.byte") : 1;
    int64_t j = (m->count >= 3 && m->vars[2].type_ != VAR_NIL) ? fl_m_int(s, m->vars[2], "string.byte") : i;
    i = fl_posrelat(i, vs->size_);
    j = fl_posrelat(j, vs->size_);
    if (i < 1) i = 1;
    if (j > vs->size_) j = vs->size_;
    if (i > j) return FakeluaAllocMultiCVar((State *) s, 0);
    int n = (int) (j - i + 1);
    CVar res = FakeluaAllocMultiCVar((State *) s, n);
    for (int k = 0; k < n; ++k) {
        cvar_m(res)->vars[k] = flcc_int((int64_t) (unsigned char) vs->data_[i - 1 + k]);
    }
    return res;
}

static CVar fl_str_char(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    int n = m ? (int) m->count : 0;
    char *buf = (char *) malloc((size_t) n + 1);
    for (int i = 0; i < n; ++i) {
        int64_t c = fl_check_int(s, m->vars[i], "char");
        if (c < 0 || c > 255) {
            free(buf);
            FakeluaThrowError((State *) s, "bad argument to 'string.char' (value out of range)");
        }
        buf[i] = (char) c;
    }
    buf[n] = 0;
    CVar res = flcc_string(s, buf, n);
    free(buf);
    return res;
}

// ===== Lua 5.4 Pattern Matching Engine =====

typedef struct PatCap {
    const char *init;
    int len; // -1 = unfinished, -2 = position capture
} PatCap;

typedef struct MatchState {
    FakeluaState *s;
    const char *src_init;
    const char *src_end;
    const char *p_end;
    int level;
    int depth;
    PatCap capture[32];
} MatchState;

static bool fl_match_class(unsigned char c, unsigned char cl) {
    bool res = false;
    unsigned char lcl = (cl >= 'A' && cl <= 'Z') ? (unsigned char) (cl + 32) : cl;
    if (lcl == 'a') res = fl_ch_alpha(c);
    else if (lcl == 'c') res = fl_ch_cntrl(c);
    else if (lcl == 'd') res = fl_ch_digit(c);
    else if (lcl == 'g') res = fl_ch_graph(c);
    else if (lcl == 'l') res = fl_ch_lower(c);
    else if (lcl == 'p') res = fl_ch_punct(c);
    else if (lcl == 's') res = fl_ch_space(c);
    else if (lcl == 'u') res = fl_ch_upper(c);
    else if (lcl == 'w') res = fl_ch_alnum(c);
    else if (lcl == 'x') res = fl_ch_xdigit(c);
    else if (lcl == 'z') res = (c == 0);
    else return (cl == c);
    return (cl >= 'a' && cl <= 'z') ? res : !res;
}

static const char *fl_classend(MatchState *ms, const char *p) {
    char c = *p++;
    if (c == '%') {
        if (p == ms->p_end) FakeluaThrowError((State *) ms->s, "malformed pattern (ends with '%')");
        return p + 1;
    }
    if (c == '[') {
        if (p < ms->p_end && *p == '^') p++;
        do {
            if (p == ms->p_end) FakeluaThrowError((State *) ms->s, "malformed pattern (missing ']')");
            if (*p++ == '%' && p < ms->p_end) p++;
        } while (p < ms->p_end && *p != ']');
        if (p == ms->p_end) FakeluaThrowError((State *) ms->s, "malformed pattern (missing ']')");
        return p + 1;
    }
    return p;
}

static bool fl_match_bracket_class(unsigned char c, const char *p, const char *ec) {
    bool sig = true;
    if (*(p + 1) == '^') {
        sig = false;
        p++;
    }
    while (++p < ec) {
        if (*p == '%') {
            p++;
            if (fl_match_class(c, (unsigned char) *p)) return sig;
        } else if ((*(p + 1) == '-') && (p + 2 < ec)) {
            p += 2;
            if ((unsigned char) *(p - 2) <= c && c <= (unsigned char) *p) return sig;
        } else if ((unsigned char) *p == c) {
            return sig;
        }
    }
    return !sig;
}

static bool fl_singlematch(MatchState *ms, const char *s, const char *p, const char *ep) {
    if (s >= ms->src_end) return false;
    unsigned char c = (unsigned char) *s;
    if (*p == '.') return true;
    if (*p == '%') return fl_match_class(c, (unsigned char) *(p + 1));
    if (*p == '[') return fl_match_bracket_class(c, p, ep - 1);
    return (unsigned char) *p == c;
}

static const char *fl_match(MatchState *ms, const char *s, const char *p);

static const char *fl_match_balance(MatchState *ms, const char *s, const char *p) {
    if (p >= ms->p_end - 1) FakeluaThrowError((State *) ms->s, "malformed pattern (missing arguments to '%b')");
    if (s >= ms->src_end || *s != *p) return (const char *) 0;
    int b = (unsigned char) *p;
    int e = (unsigned char) *(p + 1);
    int cont = 1;
    while (++s < ms->src_end) {
        if ((unsigned char) *s == e) {
            if (--cont == 0) return s + 1;
        } else if ((unsigned char) *s == b) {
            cont++;
        }
    }
    return (const char *) 0;
}

static const char *fl_max_expand(MatchState *ms, const char *s, const char *p, const char *ep) {
    int i = 0;
    while (fl_singlematch(ms, s + i, p, ep)) i++;
    while (i >= 0) {
        const char *res = fl_match(ms, s + i, ep + 1);
        if (res) return res;
        i--;
    }
    return (const char *) 0;
}

static const char *fl_min_expand(MatchState *ms, const char *s, const char *p, const char *ep) {
    while (1) {
        const char *res = fl_match(ms, s, ep + 1);
        if (res) return res;
        if (fl_singlematch(ms, s, p, ep)) s++;
        else return (const char *) 0;
    }
}

static const char *fl_start_capture(MatchState *ms, const char *s, const char *p, int what) {
    int level = ms->level;
    if (level >= 32) FakeluaThrowError((State *) ms->s, "too many captures");
    ms->capture[level].init = s;
    ms->capture[level].len = what;
    ms->level = level + 1;
    const char *res = fl_match(ms, s, p);
    if (!res) ms->level--;
    return res;
}

static const char *fl_end_capture(MatchState *ms, const char *s, const char *p) {
    int l = -1;
    for (int i = ms->level - 1; i >= 0; --i) {
        if (ms->capture[i].len == -1) { l = i; break; }
    }
    if (l < 0) FakeluaThrowError((State *) ms->s, "invalid pattern capture");
    ms->capture[l].len = (int) (s - ms->capture[l].init);
    const char *res = fl_match(ms, s, p);
    if (!res) ms->capture[l].len = -1;
    return res;
}

static const char *fl_match_capture(MatchState *ms, const char *s, int l) {
    l -= '1';
    if (l < 0 || l >= ms->level || ms->capture[l].len < 0) {
        FakeluaThrowError((State *) ms->s, "invalid capture index");
    }
    int len = ms->capture[l].len;
    if ((int) (ms->src_end - s) >= len && memcmp(ms->capture[l].init, s, (size_t) len) == 0) {
        return s + len;
    }
    return (const char *) 0;
}

static const char *fl_match(MatchState *ms, const char *s, const char *p) {
    if (ms->depth++ > 200) FakeluaThrowError((State *) ms->s, "pattern too complex");
    while (p != ms->p_end) {
        if (*p == '(') {
            const char *res = (p + 1 < ms->p_end && *(p + 1) == ')')
                                  ? fl_start_capture(ms, s, p + 2, -2)
                                  : fl_start_capture(ms, s, p + 1, -1);
            ms->depth--;
            return res;
        }
        if (*p == ')') {
            const char *res = fl_end_capture(ms, s, p + 1);
            ms->depth--;
            return res;
        }
        if (*p == '$' && (p + 1) == ms->p_end) {
            ms->depth--;
            return (s == ms->src_end) ? s : (const char *) 0;
        }
        if (*p == '%' && p + 1 < ms->p_end) {
            if (*(p + 1) == 'b') {
                s = fl_match_balance(ms, s, p + 2);
                if (!s) { ms->depth--; return (const char *) 0; }
                p += 4;
                continue;
            }
            if (*(p + 1) == 'f') {
                p += 2;
                if (p >= ms->p_end || *p != '[') FakeluaThrowError((State *) ms->s, "missing '[' after '%f' in pattern");
                const char *ep = fl_classend(ms, p);
                unsigned char prev = (s == ms->src_init) ? 0 : (unsigned char) *(s - 1);
                unsigned char curr = (s == ms->src_end) ? 0 : (unsigned char) *s;
                if (!fl_match_bracket_class(prev, p, ep - 1) && fl_match_bracket_class(curr, p, ep - 1)) {
                    p = ep;
                    continue;
                }
                ms->depth--;
                return (const char *) 0;
            }
            if (*(p + 1) >= '0' && *(p + 1) <= '9') {
                s = fl_match_capture(ms, s, (unsigned char) *(p + 1));
                if (!s) { ms->depth--; return (const char *) 0; }
                p += 2;
                continue;
            }
        }
        const char *ep = fl_classend(ms, p);
        bool m = fl_singlematch(ms, s, p, ep);
        char quant = (ep < ms->p_end) ? *ep : 0;
        if (quant == '?') {
            if (m) {
                const char *res = fl_match(ms, s + 1, ep + 1);
                if (res) { ms->depth--; return res; }
            }
            p = ep + 1;
            continue;
        }
        if (quant == '+') {
            const char *res = m ? fl_max_expand(ms, s + 1, p, ep) : (const char *) 0;
            ms->depth--;
            return res;
        }
        if (quant == '*') {
            const char *res = fl_max_expand(ms, s, p, ep);
            ms->depth--;
            return res;
        }
        if (quant == '-') {
            const char *res = fl_min_expand(ms, s, p, ep);
            ms->depth--;
            return res;
        }
        if (!m) { ms->depth--; return (const char *) 0; }
        s++;
        p = ep;
    }
    ms->depth--;
    return s;
}

static CVar fl_push_one_capture(MatchState *ms, int i, const char *s, const char *e) {
    if (i >= ms->level) {
        if (i == 0) return flcc_string(ms->s, s, (int) (e - s));
        char msg[64];
        snprintf(msg, sizeof(msg), "invalid capture index %%%d", i + 1);
        FakeluaThrowError((State *) ms->s, msg);
    }
    int l = ms->capture[i].len;
    if (l == -1) FakeluaThrowError((State *) ms->s, "unfinished capture");
    if (l == -2) return flcc_int((int64_t) (ms->capture[i].init - ms->src_init) + 1);
    return flcc_string(ms->s, ms->capture[i].init, l);
}

static CVar fl_str_find_aux(FakeluaState *s, VarMulti *m, bool is_find) {
    if (!m || m->count < 2) FakeluaThrowError((State *) s, is_find ? "bad argument to 'string.find'" : "bad argument to 'string.match'");
    VarString *vs = fl_check_str(s, m->vars[0], is_find ? "find" : "match");
    VarString *vp = fl_check_str(s, m->vars[1], is_find ? "find" : "match");
    int64_t init = (m->count >= 3 && m->vars[2].type_ != VAR_NIL) ? fl_check_int(s, m->vars[2], "find") : 1;
    init = fl_posrelat(init, vs->size_);
    if (init < 1) init = 1;
    if (init > vs->size_ + 1) return flcc_nil();

    bool plain = (is_find && m->count >= 4 && fl_is_truthy(m->vars[3]));
    if (is_find && !plain) {
        bool has_spec = false;
        for (int k = 0; k < vp->size_; ++k) {
            unsigned char ch = (unsigned char) vp->data_[k];
            if (ch == '^' || ch == 36 || ch == '*' || ch == '+' || ch == '?' ||
                ch == '.' || ch == '(' || ch == '[' || ch == '%' || ch == '-') {
                has_spec = true;
                break;
            }
        }
        if (!has_spec) plain = true;
    }
    if (plain) {
        const char *hay = vs->data_ + (init - 1);
        int hay_len = vs->size_ - (int) (init - 1);
        int plen = vp->size_;
        if (plen == 0) {
            CVar res = FakeluaAllocMultiCVar((State *) s, 2);
            cvar_m(res)->vars[0] = flcc_int(init);
            cvar_m(res)->vars[1] = flcc_int(init - 1);
            return res;
        }
        for (int i = 0; i <= hay_len - plen; ++i) {
            if (memcmp(hay + i, vp->data_, (size_t) plen) == 0) {
                CVar res = FakeluaAllocMultiCVar((State *) s, 2);
                cvar_m(res)->vars[0] = flcc_int(init + i);
                cvar_m(res)->vars[1] = flcc_int(init + i + plen - 1);
                return res;
            }
        }
        return flcc_nil();
    }

    const char *p = vp->data_;
    const char *p_end = vp->data_ + vp->size_;
    bool anchor = (p < p_end && *p == '^');
    if (anchor) p++;

    MatchState ms;
    ms.s = s;
    ms.src_init = vs->data_;
    ms.src_end = vs->data_ + vs->size_;
    ms.p_end = p_end;

    const char *s1 = vs->data_ + (init - 1);
    do {
        ms.level = 0;
        ms.depth = 0;
        const char *res_e = fl_match(&ms, s1, p);
        if (res_e) {
            if (is_find) {
                int ncap = ms.level;
                CVar out = FakeluaAllocMultiCVar((State *) s, 2 + ncap);
                cvar_m(out)->vars[0] = flcc_int((int64_t) (s1 - vs->data_) + 1);
                cvar_m(out)->vars[1] = flcc_int((int64_t) (res_e - vs->data_));
                for (int k = 0; k < ncap; ++k) {
                    cvar_m(out)->vars[2 + k] = fl_push_one_capture(&ms, k, s1, res_e);
                }
                return out;
            } else {
                int ncap = ms.level == 0 ? 1 : ms.level;
                CVar out = FakeluaAllocMultiCVar((State *) s, ncap);
                for (int k = 0; k < ncap; ++k) {
                    cvar_m(out)->vars[k] = fl_push_one_capture(&ms, k, s1, res_e);
                }
                return out;
            }
        }
    } while (s1++ < ms.src_end && !anchor);
    return flcc_nil();
}

static CVar fl_str_find(VarClosure *cl, CVar args) {
    (void) cl;
    return fl_str_find_aux(g_active_state, cvar_m(args), true);
}

static CVar fl_str_match(VarClosure *cl, CVar args) {
    (void) cl;
    return fl_str_find_aux(g_active_state, cvar_m(args), false);
}

static CVar fl_gmatch_iter(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1 || m->vars[0].type_ != VAR_TABLE) return flcc_nil();
    VarTable *st = cvar_t(m->vars[0]);
    CVar sv = fl_table_rawget(st, flcc_int(1));
    CVar pv = fl_table_rawget(st, flcc_int(2));
    int pos = (int) cvar_i(fl_table_rawget(st, flcc_int(3)));
    int last_end = (int) cvar_i(fl_table_rawget(st, flcc_int(4)));
    VarString *vs = cvar_s(sv);
    VarString *vp = cvar_s(pv);

    MatchState ms;
    ms.s = s;
    ms.src_init = vs->data_;
    ms.src_end = vs->data_ + vs->size_;
    ms.p_end = vp->data_ + vp->size_;

    for (const char *src = vs->data_ + pos; src <= ms.src_end; ++src) {
        ms.level = 0;
        ms.depth = 0;
        const char *e = fl_match(&ms, src, vp->data_);
        if (e && (int) (e - vs->data_) != last_end) {
            int new_pos = (int) (e - vs->data_);
            if (e == src) new_pos++;
            fl_table_rawset(s, st, flcc_int(3), flcc_int((int64_t) new_pos));
            fl_table_rawset(s, st, flcc_int(4), flcc_int((int64_t) (e - vs->data_)));
            int ncap = ms.level == 0 ? 1 : ms.level;
            CVar out = FakeluaAllocMultiCVar((State *) s, ncap);
            for (int k = 0; k < ncap; ++k) {
                cvar_m(out)->vars[k] = fl_push_one_capture(&ms, k, src, e);
            }
            return out;
        }
    }
    return flcc_nil();
}

static CVar fl_str_gmatch(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 2) FakeluaThrowError((State *) s, "bad argument to 'string.gmatch'");
    VarString *vs = fl_check_str(s, m->vars[0], "gmatch");
    VarString *vp = fl_check_str(s, m->vars[1], "gmatch");
    int64_t init = (m->count >= 3 && m->vars[2].type_ != VAR_NIL) ? fl_check_int(s, m->vars[2], "gmatch") : 1;
    init = fl_posrelat(init, vs->size_);
    if (init < 1) init = 1;

    CVar st = fl_table_new(s);
    fl_table_rawset(s, cvar_t(st), flcc_int(1), cvar_from_s(vs));
    fl_table_rawset(s, cvar_t(st), flcc_int(2), cvar_from_s(vp));
    fl_table_rawset(s, cvar_t(st), flcc_int(3), flcc_int(init - 1));
    fl_table_rawset(s, cvar_t(st), flcc_int(4), flcc_int(-1));

    CVar res = FakeluaAllocMultiCVar((State *) s, 3);
    cvar_m(res)->vars[0] = fl_make_native_iter_closure(s, fl_gmatch_iter);
    cvar_m(res)->vars[1] = st;
    cvar_m(res)->vars[2] = flcc_nil();
    return res;
}

static CVar fl_str_gsub(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 3) FakeluaThrowError((State *) s, "bad argument to 'string.gsub'");
    VarString *vs = fl_check_str(s, m->vars[0], "gsub");
    VarString *vp = fl_check_str(s, m->vars[1], "gsub");
    CVar repl = m->vars[2];
    int64_t max_s = (m->count >= 4 && m->vars[3].type_ != VAR_NIL)
                        ? fl_check_int(s, m->vars[3], "gsub") : (int64_t) vs->size_ + 1;

    const char *p = vp->data_;
    const char *p_end = vp->data_ + vp->size_;
    bool anchor = (p < p_end && *p == '^');
    if (anchor) p++;

    MatchState ms;
    ms.s = s;
    ms.src_init = vs->data_;
    ms.src_end = vs->data_ + vs->size_;
    ms.p_end = p_end;

    StrBuf out;
    out.init();
    const char *src = vs->data_;
    const char *lastmatch = (const char *) 0;
    int64_t n = 0;

    while (n < max_s) {
        ms.level = 0;
        ms.depth = 0;
        const char *e = fl_match(&ms, src, p);
        if (e && e != lastmatch) {
            n++;
            if (repl.type_ == VAR_STRING || repl.type_ == VAR_INT || repl.type_ == VAR_FLOAT) {
                VarString *rs = fl_check_str(s, repl, "gsub");
                for (int i = 0; i < rs->size_; ++i) {
                    if (rs->data_[i] != '%') {
                        out.push_char(rs->data_[i]);
                    } else if (++i < rs->size_) {
                        char nc = rs->data_[i];
                        if (nc == '%') out.push_char('%');
                        else if (nc == '0') out.append_n(src, (size_t) (e - src));
                        else if (nc >= '1' && nc <= '9') {
                            CVar cap = fl_push_one_capture(&ms, nc - '1', src, e);
                            CVar csv = fl_value_to_string(s, cap);
                            out.append_n(cvar_s(csv)->data_, (size_t) cvar_s(csv)->size_);
                        } else {
                            out.destroy();
                            FakeluaThrowError((State *) s, "invalid use of '%' in replacement string");
                        }
                    } else {
                        out.destroy();
                        FakeluaThrowError((State *) s, "invalid use of '%' in replacement string");
                    }
                }
            } else if (repl.type_ == VAR_CLOSURE) {
                int ncap = ms.level == 0 ? 1 : ms.level;
                CVar cargs[32];
                for (int k = 0; k < ncap; ++k) cargs[k] = fl_push_one_capture(&ms, k, src, e);
                CVar r = fl_unwrap_single(FakeluaCallClosureHost((State *) s, repl, ncap, cargs));
                if (!fl_is_truthy(r)) {
                    out.append_n(src, (size_t) (e - src));
                } else if (r.type_ != VAR_STRING && r.type_ != VAR_INT && r.type_ != VAR_FLOAT) {
                    out.destroy();
                    FakeluaThrowError((State *) s, "invalid replacement value");
                } else {
                    CVar rsv = fl_value_to_string(s, r);
                    out.append_n(cvar_s(rsv)->data_, (size_t) cvar_s(rsv)->size_);
                }
            } else if (repl.type_ == VAR_TABLE) {
                CVar key = fl_push_one_capture(&ms, 0, src, e);
                CVar r = FakeluaMetaGetTable((State *) s, repl, key);
                if (!fl_is_truthy(r)) {
                    out.append_n(src, (size_t) (e - src));
                } else if (r.type_ != VAR_STRING && r.type_ != VAR_INT && r.type_ != VAR_FLOAT) {
                    out.destroy();
                    FakeluaThrowError((State *) s, "invalid replacement value");
                } else {
                    CVar rsv = fl_value_to_string(s, r);
                    out.append_n(cvar_s(rsv)->data_, (size_t) cvar_s(rsv)->size_);
                }
            } else {
                out.destroy();
                FakeluaThrowError((State *) s, "bad argument #3 to 'string.gsub' (string/function/table expected)");
            }
            lastmatch = e;
            src = e;
        } else if (src < ms.src_end) {
            out.push_char(*src++);
        } else {
            break;
        }
        if (anchor) break;
    }
    if (src < ms.src_end) out.append_n(src, (size_t) (ms.src_end - src));

    CVar res = FakeluaAllocMultiCVar((State *) s, 2);
    cvar_m(res)->vars[0] = flcc_string(s, out.data, (int) out.len);
    cvar_m(res)->vars[1] = flcc_int(n);
    out.destroy();
    return res;
}

// ===== Lua 5.4 string.format =====

static void fl_format_quoted(StrBuf *sb, const CVar *vp) {
    int ty = vp->type_;
    if (ty == VAR_STRING) {
        VarString *vs = (VarString *) (uintptr_t) vp->raw_;
        if (!vs) return;
        sb->push_char('"');
        for (int i = 0; i < vs->size_; ++i) {
            unsigned char c = (unsigned char) vs->data_[i];
            if (c == '"' || c == '\\' || c == '\n') {
                sb->push_char('\\');
                sb->push_char((char) c);
            } else if (fl_ch_cntrl(c)) {
                char buf[8];
                if (i + 1 < vs->size_ && fl_ch_digit((unsigned char) vs->data_[i + 1])) {
                    snprintf(buf, sizeof(buf), "\\%03d", (int) c);
                } else {
                    snprintf(buf, sizeof(buf), "\\%d", (int) c);
                }
                sb->append(buf);
            } else {
                sb->push_char((char) c);
            }
        }
        sb->push_char('"');
    } else if (ty == VAR_INT) {
        int64_t iv = vp->raw_;
        int64_t min_i64 = -9223372036854775807LL - 1LL;
        if (iv == min_i64) sb->append("0x8000000000000000");
        else sb->append_int(iv);
    } else if (ty == VAR_FLOAT) {
        double dv = cvar_f(*vp);
        if (dv != dv) { sb->append("(0/0)"); }
        else if (dv > 1.7976931348623157e+308) { sb->append("1e9999"); }
        else if (dv < -1.7976931348623157e+308) { sb->append("-1e9999"); }
        else { char buf[64]; snprintf(buf, sizeof(buf), "%a", dv); sb->append(buf); }
    } else if (ty == VAR_BOOL) {
        sb->append((vp->raw_ & 1) ? "true" : "false");
    } else if (ty == VAR_NIL) {
        sb->append("nil");
    } else {
        sb->destroy();
        FakeluaThrowError((State *) g_active_state, "value has no literal form");
    }
}

static void fl_fmt_append_c(FakeluaState *s, StrBuf *out, const char *spec, CVar v) {
    char tmp[256];
    int n = snprintf(tmp, sizeof(tmp), spec, (int) fl_check_int(s, v, "format"));
    if (n > 0) out->append_n(tmp, (size_t) n);
}
static void fl_fmt_append_i(FakeluaState *s, StrBuf *out, const char *spec, CVar v) {
    long long iv = (long long) fl_check_int(s, v, "format");
    char tmp[256];
    int n = snprintf(tmp, sizeof(tmp), spec, iv);
    if (n >= (int) sizeof(tmp)) {
        char *buf = (char *) malloc((size_t) n + 1);
        if (buf) { snprintf(buf, (size_t) n + 1, spec, iv); out->append_n(buf, (size_t) n); free(buf); }
    } else if (n > 0) out->append_n(tmp, (size_t) n);
}
static void fl_fmt_append_u(FakeluaState *s, StrBuf *out, const char *spec, CVar v) {
    unsigned long long uv = (unsigned long long) fl_check_int(s, v, "format");
    char tmp[256];
    int n = snprintf(tmp, sizeof(tmp), spec, uv);
    if (n >= (int) sizeof(tmp)) {
        char *buf = (char *) malloc((size_t) n + 1);
        if (buf) { snprintf(buf, (size_t) n + 1, spec, uv); out->append_n(buf, (size_t) n); free(buf); }
    } else if (n > 0) out->append_n(tmp, (size_t) n);
}
static void fl_fmt_append_f(FakeluaState *s, StrBuf *out, const char *spec, CVar v) {
    double dv = 0.0;
    if (v.type_ == VAR_INT) dv = (double) cvar_i(v);
    else if (v.type_ == VAR_FLOAT) dv = cvar_f(v);
    else {
        bool is_i = false; int64_t iv = 0;
        if (fl_m_try_str_num(s, v, &is_i, &iv, &dv)) {
            if (is_i) dv = (double) iv;
        } else {
            out->destroy();
            FakeluaThrowError((State *) s, "bad argument to 'format' (number expected)");
        }
    }
    char tmp[512];
    int n = snprintf(tmp, sizeof(tmp), spec, dv);
    if (n > 0) out->append_n(tmp, (size_t) n);
}
static void fl_fmt_append_s(FakeluaState *s, StrBuf *out, const char *spec, int si, CVar v) {
    if ((v.type_ == VAR_TABLE && fl_get_mm(s, v, "__tostring").type_ == VAR_NIL) || v.type_ == VAR_CLOSURE) {
        out->destroy();
        FakeluaThrowError((State *) s, "bad argument to 'format' (string expected)");
    }
    CVar sv = fl_value_to_string(s, v);
    VarString *vs = cvar_s(sv);
    if (si == 1) {
        out->append_n(vs->data_, (size_t) vs->size_);
    } else {
        for (int k = 0; k < vs->size_; ++k) {
            if (vs->data_[k] == 0) {
                out->destroy();
                FakeluaThrowError((State *) s, "bad argument to 'format' (string contains zeros)");
            }
        }
        const char *cs = fl_arena_cstr(s, vs->data_, vs->size_);
        char tmp[512];
        int n = snprintf(tmp, sizeof(tmp), spec, cs);
        if (n >= (int) sizeof(tmp)) {
            char *buf = (char *) malloc((size_t) n + 1);
            if (buf) { snprintf(buf, (size_t) n + 1, spec, cs); out->append_n(buf, (size_t) n); free(buf); }
        } else if (n > 0) out->append_n(tmp, (size_t) n);
    }
}
static void fl_format_one(FakeluaState *s, StrBuf *out, char *spec, int si, char conv, const CVar *vp) {
    // Validate flags vs conversion specifier (Lua 5.4 strictness)
    bool f_plus = false, f_space = false, f_hash = false, f_zero = false;
    for (int k = 1; k < si; ++k) {
        if (spec[k] == '+') f_plus = true;
        else if (spec[k] == ' ') f_space = true;
        else if (spec[k] == '#') f_hash = true;
        else if (spec[k] == '0' && k > 0 && (spec[k-1] == '%' || spec[k-1] == '-' || spec[k-1] == '+' || spec[k-1] == ' ' || spec[k-1] == '#')) f_zero = true;
        else break;
    }
    if ((conv == 's' && (f_plus || f_space || f_hash || f_zero)) ||
        ((conv == 'd' || conv == 'i') && f_hash) ||
        (conv == 'u' && (f_plus || f_space || f_hash)) ||
        ((conv == 'x' || conv == 'X' || conv == 'o') && (f_plus || f_space))) {
        out->destroy();
        FakeluaThrowError((State *) s, "invalid conversion in 'format'");
    }
    CVar v = *vp;
    if (conv == 'c') { spec[si++] = 'c'; spec[si] = 0; fl_fmt_append_c(s, out, spec, v); return; }
    if (conv == 'd' || conv == 'i') { spec[si++] = 'l'; spec[si++] = 'l'; spec[si++] = 'd'; spec[si] = 0; fl_fmt_append_i(s, out, spec, v); return; }
    if (conv == 'u' || conv == 'o' || conv == 'x' || conv == 'X') { spec[si++] = 'l'; spec[si++] = 'l'; spec[si++] = conv; spec[si] = 0; fl_fmt_append_u(s, out, spec, v); return; }
    if (conv == 'f' || conv == 'e' || conv == 'E' || conv == 'g' || conv == 'G' || conv == 'a' || conv == 'A') { spec[si++] = conv; spec[si] = 0; fl_fmt_append_f(s, out, spec, v); return; }
    if (conv == 'q') {
        if (si > 1) { out->destroy(); FakeluaThrowError((State *) s, "specifier '%q' cannot have modifiers"); }
        fl_format_quoted(out, &v);
        return;
    }
    if (conv == 'p') {
        char tmp[64];
        if (v.type_ == VAR_INT) {
            int n = snprintf(tmp, sizeof(tmp), "0x%llx", (unsigned long long) cvar_i(v));
            if (n > 0) out->append_n(tmp, (size_t) n);
        } else if (v.type_ == VAR_FLOAT) {
            int64_t iv = 0;
            if (!fl_double_fits_int64(cvar_f(v), &iv)) {
                out->destroy();
                FakeluaThrowError((State *) s, "bad argument to 'format' (number has no integer representation)");
            }
            int n = snprintf(tmp, sizeof(tmp), "0x%llx", (unsigned long long) iv);
            if (n > 0) out->append_n(tmp, (size_t) n);
        } else if (v.type_ == VAR_CLOSURE) {
            int n = snprintf(tmp, sizeof(tmp), "0x%llx", (unsigned long long) (uintptr_t) v.raw_);
            if (n > 0) out->append_n(tmp, (size_t) n);
        } else if (v.type_ == VAR_NIL) {
            out->append("0x0");
        } else {
            out->destroy();
            FakeluaThrowError((State *) s, "bad argument to 'format' (number expected)");
        }
        return;
    }
    if (conv == 's') { spec[si++] = 's'; spec[si] = 0; fl_fmt_append_s(s, out, spec, si - 1, v); return; }
    out->destroy();
    FakeluaThrowError((State *) s, "invalid conversion in 'format'");
}

static CVar fl_str_format(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument #1 to 'string.format' (string expected)");
    VarString *fmt = fl_check_str(s, m->vars[0], "format");
    StrBuf out;
    out.init();
    int arg_i = 1;
    const char *p = fmt->data_;
    const char *end = fmt->data_ + fmt->size_;

    while (p < end) {
        if (*p != '%') {
            out.push_char(*p++);
            continue;
        }
        p++;
        if (p < end && *p == '%') {
            out.push_char('%');
            p++;
            continue;
        }
        char spec[64];
        int si = 0;
        spec[si++] = '%';
        while (p < end && (*p == '-' || *p == '+' || *p == ' ' || *p == '#' || *p == '0') && si < 50) spec[si++] = *p++;
        int w_digits = 0;
        while (p < end && *p >= '0' && *p <= '9' && si < 50) { spec[si++] = *p++; w_digits++; if (w_digits > 5) { out.destroy(); FakeluaThrowError((State *) s, "invalid format (width or precision too long)"); } }
        if (p < end && *p == '.') {
            spec[si++] = *p++;
            int p_digits = 0;
            while (p < end && *p >= '0' && *p <= '9' && si < 50) { spec[si++] = *p++; p_digits++; if (p_digits > 5) { out.destroy(); FakeluaThrowError((State *) s, "invalid format (width or precision too long)"); } }
        }
        if (p >= end) { out.destroy(); FakeluaThrowError((State *) s, "invalid conversion in 'format'"); }
        char conv = *p++;
        if (conv != 'c' && conv != 'd' && conv != 'i' && conv != 'u' && conv != 'o' &&
            conv != 'x' && conv != 'X' && conv != 'f' && conv != 'e' && conv != 'E' &&
            conv != 'g' && conv != 'G' && conv != 'a' && conv != 'A' && conv != 'q' &&
            conv != 'p' && conv != 's') {
            out.destroy();
            FakeluaThrowError((State *) s, "invalid conversion in 'format'");
        }
        if (arg_i >= (int) m->count) { out.destroy(); FakeluaThrowError((State *) s, "no value for format specifier"); }
        CVar v = m->vars[arg_i++];
        fl_format_one(s, &out, spec, si, conv, &v);
    }

    CVar res = flcc_string(s, out.data, (int) out.len);
    out.destroy();
    return res;
}

// ===== Lua 5.4 string.pack / string.unpack / string.packsize =====

static int fl_pack_get_num(const char **fmt, int def_val) {
    if (!fl_ch_digit((unsigned char) **fmt)) return def_val;
    int64_t a = 0;
    while (fl_ch_digit((unsigned char) **fmt)) {
        a = a * 10 + (**fmt - '0');
        if (a > 67108864LL) FakeluaThrowError((State *) g_active_state, "format result too large");
        (*fmt)++;
    }
    return (int) a;
}

static void fl_pack_int(StrBuf *sb, uint64_t val, int sz, bool little, bool is_signed) {
    (void) is_signed;
    unsigned char buf[16];
    for (int i = 0; i < sz; ++i) {
        buf[little ? i : (sz - 1 - i)] = (unsigned char) ((val >> (i * 8)) & 0xFFu);
    }
    sb->append_n((const char *) buf, (size_t) sz);
}

static uint64_t fl_unpack_int(const unsigned char *p, int sz, bool little, bool is_signed) {
    uint64_t res = 0;
    for (int i = 0; i < sz; ++i) {
        res |= ((uint64_t) p[little ? i : (sz - 1 - i)]) << (i * 8);
    }
    if (is_signed && sz < 8) {
        uint64_t sign_bit = 1ULL << (sz * 8 - 1);
        if (res & sign_bit) res |= ~(sign_bit * 2ULL - 1ULL);
    }
    return res;
}

static int fl_pack_item_size(char opt, const char **p) {
    if (opt == 'b' || opt == 'B' || opt == 'x') return 1;
    if (opt == 'h' || opt == 'H') return 2;
    if (opt == 'l' || opt == 'L' || opt == 'j' || opt == 'J' || opt == 'T' || opt == 'd' || opt == 'n') return 8;
    if (opt == 'f') return 4;
    if (opt == 'i' || opt == 'I') { int sz = fl_pack_get_num(p, 4); if (sz < 1 || sz > 8) FakeluaThrowError((State *) g_active_state, "integral size out of limits"); return sz; }
    if (opt == 'c') return fl_pack_get_num(p, 0);
    return 0;
}


static bool fl_pack_to_number(CVar v, double *out) {
    if (v.type_ == VAR_INT) { *out = (double) cvar_i(v); return true; }
    if (v.type_ == VAR_FLOAT) { *out = cvar_f(v); return true; }
    if (v.type_ == VAR_STRING && cvar_s(v)) {
        VarString *vs = cvar_s(v);
        char tmp[128];
        if (vs->size_ <= 0 || vs->size_ >= (int) sizeof(tmp)) return false;
        memcpy(tmp, vs->data_, (size_t) vs->size_);
        tmp[vs->size_] = 0;
        char *st = tmp;
        while (*st == ' ' || *st == '\t' || *st == '\n' || *st == '\r' || *st == '\f' || *st == '\v') st++;
        if (*st == 0) return false;
        char *endp = (char *) 0;
        double d = strtod(st, &endp);
        if (endp == st) return false;
        while (*endp == ' ' || *endp == '\t' || *endp == '\n' || *endp == '\r' || *endp == '\f' || *endp == '\v') endp++;
        if (*endp != 0) return false;
        *out = d;
        return true;
    }
    return false;
}

static bool fl_pack_valid_x_next(char sub) {
    return sub == 'b' || sub == 'B' || sub == 'h' || sub == 'H' || sub == 'l' || sub == 'L' ||
           sub == 'j' || sub == 'J' || sub == 'T' || sub == 'i' || sub == 'I' ||
           sub == 'f' || sub == 'd' || sub == 'n' || sub == 'c' || sub == 'z' || sub == 's' || sub == 'x';
}

static CVar fl_str_packsize(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument #1 to 'string.packsize'");
    VarString *fmt = fl_check_str(s, m->vars[0], "packsize");
    const char *p = fl_arena_cstr(s, fmt->data_, fmt->size_);
    const char *end = p + fmt->size_;
    int max_align = 1;
    int64_t total = 0;
    while (p < end) {
        char opt = *p++;
        if (opt == ' ' || opt == '<' || opt == '>' || opt == '=') continue;
        if (opt == '!') {
            max_align = fl_pack_get_num(&p, 8);
            if (max_align < 1 || max_align > 16 || (max_align & (max_align - 1)) != 0) {
                FakeluaThrowError((State *) s, "format asks for non-power-of-two alignment");
            }
            continue;
        }
        if (opt == 'z') FakeluaThrowError((State *) s, "variable-length format in 'packsize'");
        if (opt == 's') return flcc_nil();
        if (opt == 'X') {
            if (p >= end || !fl_pack_valid_x_next(*p)) FakeluaThrowError((State *) s, "invalid next option for option 'X'");
            char sub = *p++;
            int al = fl_pack_item_size(sub, &p);
            if (al > max_align) al = max_align;
            if (al > 1) { int rem = (int) (total % al); if (rem) total += (al - rem); }
            continue;
        }
        int sz = fl_pack_item_size(opt, &p);
        if (sz <= 0) return flcc_nil();
        int al = (opt == 'c' || opt == 'x') ? 1 : sz;
        if (al > max_align) al = max_align;
        if (al > 1) { int rem = (int) (total % al); if (rem) total += (al - rem); }
        total += sz;
    }
    return flcc_int(total);
}

static CVar fl_str_pack(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument #1 to 'string.pack'");
    VarString *fmt = fl_check_str(s, m->vars[0], "pack");
    const char *p = fl_arena_cstr(s, fmt->data_, fmt->size_);
    const char *end = p + fmt->size_;
    bool little = true;
    int max_align = 1;
    int arg_i = 1;
    StrBuf sb;
    sb.init();

    while (p < end) {
        char opt = *p++;
        if (opt == ' ') continue;
        if (opt == '<' || opt == '=') { little = true; continue; }
        if (opt == '>') { little = false; continue; }
        if (opt == '!') {
            max_align = fl_pack_get_num(&p, 8);
            if (max_align < 1 || max_align > 16 || (max_align & (max_align - 1)) != 0) {
                sb.destroy();
                FakeluaThrowError((State *) s, "format asks for non-power-of-two alignment");
            }
            continue;
        }
        if (opt == 'x') { sb.push_char(0); continue; }
        if (opt == 'X') {
            if (p >= end || !fl_pack_valid_x_next(*p)) { sb.destroy(); FakeluaThrowError((State *) s, "invalid next option for option 'X'"); }
            {
                char sub = *p++;
                int al = fl_pack_item_size(sub, &p);
                if (al > max_align) al = max_align;
                if (al > 1) { while ((int) sb.len % al != 0) sb.push_char(0); }
            }
            continue;
        }
        if (!(opt == 'b' || opt == 'B' || opt == 'h' || opt == 'H' || opt == 'l' || opt == 'L' ||
              opt == 'j' || opt == 'J' || opt == 'T' || opt == 'i' || opt == 'I' ||
              opt == 'f' || opt == 'd' || opt == 'n' || opt == 'c' || opt == 'z' || opt == 's')) {
            sb.destroy();
            return flcc_nil();
        }
        if (arg_i >= (int) m->count) { sb.destroy(); FakeluaThrowError((State *) s, "missing argument in 'string.pack'"); }
        CVar v = m->vars[arg_i++];
        if (opt == 'b' || opt == 'B' || opt == 'h' || opt == 'H' || opt == 'l' || opt == 'L' ||
            opt == 'j' || opt == 'J' || opt == 'T' || opt == 'i' || opt == 'I') {
            int sz = fl_pack_item_size(opt, &p);
            int al = sz > max_align ? max_align : sz;
            if (al > 1) { while ((int) sb.len % al != 0) sb.push_char(0); }
            bool is_signed = (opt == 'b' || opt == 'h' || opt == 'l' || opt == 'j' || opt == 'i');
            if (sz < 1 || sz > 16) { sb.destroy(); FakeluaThrowError((State *) s, "integral size out of limits"); }
            int64_t iv = fl_check_int(s, v, "pack");
            if (sz < 8) {
                if (is_signed) {
                    int64_t lo = -((int64_t) 1 << (sz * 8 - 1));
                    int64_t hi = ((int64_t) 1 << (sz * 8 - 1)) - 1;
                    if (iv < lo || iv > hi) { sb.destroy(); FakeluaThrowError((State *) s, "integer overflow in 'string.pack'"); }
                } else {
                    uint64_t hi = ((uint64_t) 1 << (sz * 8)) - 1;
                    if (iv < 0 || (uint64_t) iv > hi) { sb.destroy(); FakeluaThrowError((State *) s, "unsigned overflow in 'string.pack'"); }
                }
            }
            fl_pack_int(&sb, (uint64_t) iv, sz, little, is_signed);
        } else if (opt == 'f') {
            int al = 4 > max_align ? max_align : 4;
            if (al > 1) { while ((int) sb.len % al != 0) sb.push_char(0); }
            double fvd = 0.0;
            if (!fl_pack_to_number(v, &fvd)) { sb.destroy(); FakeluaThrowError((State *) s, "bad argument to 'string.pack' (number expected)"); }
            float fv = (float) fvd;
            unsigned char b4[4];
            memcpy(b4, &fv, 4);
            if (!little) { unsigned char t0 = b4[0]; b4[0] = b4[3]; b4[3] = t0; t0 = b4[1]; b4[1] = b4[2]; b4[2] = t0; }
            sb.append_n((const char *) b4, 4);
        } else if (opt == 'd' || opt == 'n') {
            int al = 8 > max_align ? max_align : 8;
            if (al > 1) { while ((int) sb.len % al != 0) sb.push_char(0); }
            double dv = 0.0;
            if (!fl_pack_to_number(v, &dv)) { sb.destroy(); FakeluaThrowError((State *) s, "bad argument to 'string.pack' (number expected)"); }
            unsigned char b8[8];
            memcpy(b8, &dv, 8);
            if (!little) { for (int k = 0; k < 4; ++k) { unsigned char t0 = b8[k]; b8[k] = b8[7 - k]; b8[7 - k] = t0; } }
            sb.append_n((const char *) b8, 8);
        } else if (opt == 'c') {
            int sz = fl_pack_get_num(&p, 0);
            VarString *sv = fl_check_str(s, v, "pack");
            if (sv->size_ > sz) { sb.destroy(); FakeluaThrowError((State *) s, "string longer than given size"); }
            int copy_n = sv->size_ < sz ? sv->size_ : sz;
            sb.append_n(sv->data_, (size_t) copy_n);
            for (int k = copy_n; k < sz; ++k) sb.push_char(0);
        } else if (opt == 'z') {
            VarString *sv = fl_check_str(s, v, "pack");
            for (int k = 0; k < sv->size_; ++k) {
                if (sv->data_[k] == 0) { sb.destroy(); FakeluaThrowError((State *) s, "string contains zeros"); }
            }
            sb.append_n(sv->data_, (size_t) sv->size_);
            sb.push_char(0);
        } else if (opt == 's') {
            int lsz = fl_pack_get_num(&p, 8);
            VarString *sv = fl_check_str(s, v, "pack");
            fl_pack_int(&sb, (uint64_t) sv->size_, lsz, little, false);
            sb.append_n(sv->data_, (size_t) sv->size_);
        } else {
            sb.destroy();
            return flcc_nil();
        }
    }
    CVar res = flcc_string(s, sb.data, (int) sb.len);
    sb.destroy();
    return res;
}

static CVar fl_str_unpack(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 2) FakeluaThrowError((State *) s, "bad argument to 'string.unpack'");
    VarString *fmt = fl_check_str(s, m->vars[0], "unpack");
    VarString *data = fl_check_str(s, m->vars[1], "unpack");
    int64_t pos = (m->count >= 3 && m->vars[2].type_ != VAR_NIL) ? fl_check_int(s, m->vars[2], "unpack") : 1;
    pos = fl_posrelat(pos, data->size_);
    if (pos < 1 || pos > data->size_ + 1) return flcc_nil();

    const char *p = fl_arena_cstr(s, fmt->data_, fmt->size_);
    const char *end = p + fmt->size_;
    const unsigned char *buf = (const unsigned char *) data->data_;
    int idx = (int) (pos - 1);
    bool little = true;
    int max_align = 1;
    CVar out[32];
    int out_n = 0;

    while (p < end && out_n < 31) {
        char opt = *p++;
        if (opt == ' ') continue;
        if (opt == '<' || opt == '=') { little = true; continue; }
        if (opt == '>') { little = false; continue; }
        if (opt == '!') {
            max_align = fl_pack_get_num(&p, 8);
            if (max_align < 1 || max_align > 16 || (max_align & (max_align - 1)) != 0) {
                FakeluaThrowError((State *) s, "format asks for non-power-of-two alignment");
            }
            continue;
        }
        if (opt == 'x') {
            if (idx + 1 > data->size_) FakeluaThrowError((State *) s, "data string too short");
            idx += 1;
            continue;
        }
        if (opt == 'X') {
            if (p >= end || !fl_pack_valid_x_next(*p)) FakeluaThrowError((State *) s, "invalid next option for option 'X'");
            {
                char sub = *p++;
                int al = fl_pack_item_size(sub, &p);
                if (al > max_align) al = max_align;
                if (al > 1) { int rem = idx % al; if (rem) idx += (al - rem); }
            }
            continue;
        }
        if (opt == 'b' || opt == 'B' || opt == 'h' || opt == 'H' || opt == 'l' || opt == 'L' ||
            opt == 'j' || opt == 'J' || opt == 'T' || opt == 'i' || opt == 'I') {
            int sz = fl_pack_item_size(opt, &p);
            int al = sz > max_align ? max_align : sz;
            if (al > 1) { int rem = idx % al; if (rem) idx += (al - rem); }
            if (idx + sz > data->size_) FakeluaThrowError((State *) s, "data string too short");
            bool is_signed = (opt == 'b' || opt == 'h' || opt == 'l' || opt == 'j' || opt == 'i');
            out[out_n++] = flcc_int((int64_t) fl_unpack_int(buf + idx, sz, little, is_signed));
            idx += sz;
        } else if (opt == 'f') {
            int al = 4 > max_align ? max_align : 4;
            if (al > 1) { int rem = idx % al; if (rem) idx += (al - rem); }
            if (idx + 4 > data->size_) FakeluaThrowError((State *) s, "data string too short");
            unsigned char b4[4];
            memcpy(b4, buf + idx, 4);
            if (!little) { unsigned char t0 = b4[0]; b4[0] = b4[3]; b4[3] = t0; t0 = b4[1]; b4[1] = b4[2]; b4[2] = t0; }
            float fv = 0.0f;
            memcpy(&fv, b4, 4);
            out[out_n++] = flcc_float((double) fv);
            idx += 4;
        } else if (opt == 'd' || opt == 'n') {
            int al = 8 > max_align ? max_align : 8;
            if (al > 1) { int rem = idx % al; if (rem) idx += (al - rem); }
            if (idx + 8 > data->size_) FakeluaThrowError((State *) s, "data string too short");
            unsigned char b8[8];
            memcpy(b8, buf + idx, 8);
            if (!little) { for (int k = 0; k < 4; ++k) { unsigned char t0 = b8[k]; b8[k] = b8[7 - k]; b8[7 - k] = t0; } }
            double dv = 0.0;
            memcpy(&dv, b8, 8);
            out[out_n++] = flcc_float(dv);
            idx += 8;
        } else if (opt == 'c') {
            int sz = fl_pack_get_num(&p, 0);
            if (idx + sz > data->size_) FakeluaThrowError((State *) s, "data string too short");
            out[out_n++] = flcc_string(s, data->data_ + idx, sz);
            idx += sz;
        } else if (opt == 'z') {
            int start = idx;
            while (idx < data->size_ && buf[idx] != 0) idx++;
            if (idx >= data->size_) FakeluaThrowError((State *) s, "unfinished string for format 'z'");
            out[out_n++] = flcc_string(s, data->data_ + start, idx - start);
            idx++;
        } else if (opt == 's') {
            int lsz = fl_pack_get_num(&p, 8);
            if (idx + lsz > data->size_) FakeluaThrowError((State *) s, "data string too short");
            int slen = (int) fl_unpack_int(buf + idx, lsz, little, false);
            idx += lsz;
            if (idx + slen > data->size_) FakeluaThrowError((State *) s, "data string too short");
            out[out_n++] = flcc_string(s, data->data_ + idx, slen);
            idx += slen;
        }
    }
    out[out_n++] = flcc_int((int64_t) idx + 1);
    CVar res = FakeluaAllocMultiCVar((State *) s, out_n);
    for (int i = 0; i < out_n; ++i) cvar_m(res)->vars[i] = out[i];
    return res;
}

static int fl_str_cmp_pair(FakeluaState *s, VarMulti *m, const char *fn) {
    if (!m || m->count < 2) FakeluaThrowError((State *) s, "bad argument to 'string.compare'");
    VarString *a = fl_check_str(s, m->vars[0], fn);
    VarString *b = fl_check_str(s, m->vars[1], fn);
    int n = a->size_ < b->size_ ? a->size_ : b->size_;
    if (n > 0) {
        int c = memcmp(a->data_, b->data_, (size_t) n);
        if (c != 0) return c < 0 ? -1 : 1;
    }
    if (a->size_ < b->size_) return -1;
    if (a->size_ > b->size_) return 1;
    return 0;
}
static CVar fl_str_compare(VarClosure *cl, CVar args) { (void) cl; return flcc_int((int64_t) fl_str_cmp_pair(g_active_state, cvar_m(args), "compare")); }
static CVar fl_str_lt(VarClosure *cl, CVar args) { (void) cl; return flcc_bool(fl_str_cmp_pair(g_active_state, cvar_m(args), "lt") < 0); }
static CVar fl_str_le(VarClosure *cl, CVar args) { (void) cl; return flcc_bool(fl_str_cmp_pair(g_active_state, cvar_m(args), "le") <= 0); }
static CVar fl_str_gt(VarClosure *cl, CVar args) { (void) cl; return flcc_bool(fl_str_cmp_pair(g_active_state, cvar_m(args), "gt") > 0); }
static CVar fl_str_ge(VarClosure *cl, CVar args) { (void) cl; return flcc_bool(fl_str_cmp_pair(g_active_state, cvar_m(args), "ge") >= 0); }

static bool fl_str_is_space(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}
static unsigned char fl_str_tolower_ch(unsigned char c) {
    return (c >= 'A' && c <= 'Z') ? (unsigned char) (c + 32) : c;
}
static CVar fl_str_trim(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument #1 to 'string.trim' (string expected)");
    VarString *vs = fl_check_str(s, m->vars[0], "trim");
    int l = 0, r = vs->size_;
    while (l < r && fl_str_is_space((unsigned char) vs->data_[l])) l++;
    while (r > l && fl_str_is_space((unsigned char) vs->data_[r - 1])) r--;
    return flcc_string(s, vs->data_ + l, r - l);
}
static CVar fl_str_trim_left(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument #1 to 'string.trim_left' (string expected)");
    VarString *vs = fl_check_str(s, m->vars[0], "trim_left");
    int l = 0, r = vs->size_;
    while (l < r && fl_str_is_space((unsigned char) vs->data_[l])) l++;
    return flcc_string(s, vs->data_ + l, r - l);
}
static CVar fl_str_trim_right(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument #1 to 'string.trim_right' (string expected)");
    VarString *vs = fl_check_str(s, m->vars[0], "trim_right");
    int r = vs->size_;
    while (r > 0 && fl_str_is_space((unsigned char) vs->data_[r - 1])) r--;
    return flcc_string(s, vs->data_, r);
}
static CVar fl_str_split(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 2) FakeluaThrowError((State *) s, "bad argument to 'string.split' (string expected)");
    VarString *vs = fl_check_str(s, m->vars[0], "split");
    VarString *sep = fl_check_str(s, m->vars[1], "split");
    CVar tbl = fl_table_new(s);
    VarTable *t = cvar_t(tbl);
    int64_t idx = 1;
    if (sep->size_ == 0) {
        FakeluaThrowError((State *) s, "bad argument #2 to 'string.split' (separator must not be empty)");
    }
    int pos = 0;
    while (pos <= vs->size_) {
        int found = -1;
        for (int i = pos; i <= vs->size_ - sep->size_; ++i) {
            if (memcmp(vs->data_ + i, sep->data_, (size_t) sep->size_) == 0) { found = i; break; }
        }
        if (found < 0) {
            fl_table_rawset(s, t, flcc_int(idx++), flcc_string(s, vs->data_ + pos, vs->size_ - pos));
            break;
        }
        fl_table_rawset(s, t, flcc_int(idx++), flcc_string(s, vs->data_ + pos, found - pos));
        pos = found + sep->size_;
    }
    return tbl;
}
static CVar fl_str_join(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1 || m->vars[0].type_ != VAR_TABLE || !cvar_t(m->vars[0])) {
        FakeluaThrowError((State *) s, "bad argument #1 to 'string.join' (table expected)");
    }
    if (m->count < 2) {
        FakeluaThrowError((State *) s, "bad argument #2 to 'string.join' (string expected)");
    }
    VarTable *t = cvar_t(m->vars[0]);
    VarString *sv = fl_check_str(s, m->vars[1], "join");
    const char *sep = sv->data_;
    int sep_len = sv->size_;
    int64_t n = fl_table_rawlen(t);
    StrBuf sb;
    sb.init();
    for (int64_t i = 1; i <= n; ++i) {
        if (i > 1 && sep_len > 0) sb.append_n(sep, (size_t) sep_len);
        CVar v = fl_table_rawget(t, flcc_int(i));
        VarString *es = fl_check_str(s, v, "join");
        sb.append_n(es->data_, (size_t) es->size_);
    }
    CVar res = flcc_string(s, sb.data, (int) sb.len);
    sb.destroy();
    return res;
}
static CVar fl_str_starts_with(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 2) FakeluaThrowError((State *) s, "bad argument to 'string.starts_with'");
    VarString *a = fl_check_str(s, m->vars[0], "starts_with");
    VarString *b = fl_check_str(s, m->vars[1], "starts_with");
    if (b->size_ > a->size_) return flcc_bool(false);
    return flcc_bool(b->size_ == 0 || memcmp(a->data_, b->data_, (size_t) b->size_) == 0);
}
static CVar fl_str_ends_with(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 2) FakeluaThrowError((State *) s, "bad argument to 'string.ends_with'");
    VarString *a = fl_check_str(s, m->vars[0], "ends_with");
    VarString *b = fl_check_str(s, m->vars[1], "ends_with");
    if (b->size_ > a->size_) return flcc_bool(false);
    return flcc_bool(b->size_ == 0 || memcmp(a->data_ + (a->size_ - b->size_), b->data_, (size_t) b->size_) == 0);
}
static CVar fl_str_contains(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 2) FakeluaThrowError((State *) s, "bad argument to 'string.contains'");
    VarString *a = fl_check_str(s, m->vars[0], "contains");
    VarString *b = fl_check_str(s, m->vars[1], "contains");
    if (b->size_ == 0) return flcc_bool(true);
    if (b->size_ > a->size_) return flcc_bool(false);
    for (int i = 0; i <= a->size_ - b->size_; ++i) {
        if (memcmp(a->data_ + i, b->data_, (size_t) b->size_) == 0) return flcc_bool(true);
    }
    return flcc_bool(false);
}
static CVar fl_str_replace(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 3) FakeluaThrowError((State *) s, "bad argument to 'string.replace'");
    VarString *vs = fl_check_str(s, m->vars[0], "replace");
    VarString *oldv = fl_check_str(s, m->vars[1], "replace");
    VarString *newv = fl_check_str(s, m->vars[2], "replace");
    if (oldv->size_ == 0) FakeluaThrowError((State *) s, "bad argument #2 to 'string.replace' (from must not be empty)");
    StrBuf sb;
    sb.init();
    int pos = 0;
    while (pos <= vs->size_ - oldv->size_) {
        if (memcmp(vs->data_ + pos, oldv->data_, (size_t) oldv->size_) == 0) {
            sb.append_n(newv->data_, (size_t) newv->size_);
            pos += oldv->size_;
        } else {
            sb.push_char(vs->data_[pos++]);
        }
    }
    if (pos < vs->size_) sb.append_n(vs->data_ + pos, (size_t) (vs->size_ - pos));
    CVar res = flcc_string(s, sb.data, (int) sb.len);
    sb.destroy();
    return res;
}
static CVar fl_str_iequals(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 2) FakeluaThrowError((State *) s, "bad argument to 'string.iequals'");
    VarString *a = fl_check_str(s, m->vars[0], "iequals");
    VarString *b = fl_check_str(s, m->vars[1], "iequals");
    if (a->size_ != b->size_) return flcc_bool(false);
    for (int i = 0; i < a->size_; ++i) {
        if (fl_str_tolower_ch((unsigned char) a->data_[i]) != fl_str_tolower_ch((unsigned char) b->data_[i])) return flcc_bool(false);
    }
    return flcc_bool(true);
}
static CVar fl_str_istarts_with(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 2) FakeluaThrowError((State *) s, "bad argument to 'string.istarts_with'");
    VarString *a = fl_check_str(s, m->vars[0], "istarts_with");
    VarString *b = fl_check_str(s, m->vars[1], "istarts_with");
    if (b->size_ > a->size_) return flcc_bool(false);
    for (int i = 0; i < b->size_; ++i) {
        if (fl_str_tolower_ch((unsigned char) a->data_[i]) != fl_str_tolower_ch((unsigned char) b->data_[i])) return flcc_bool(false);
    }
    return flcc_bool(true);
}
static CVar fl_str_iends_with(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 2) FakeluaThrowError((State *) s, "bad argument to 'string.iends_with'");
    VarString *a = fl_check_str(s, m->vars[0], "iends_with");
    VarString *b = fl_check_str(s, m->vars[1], "iends_with");
    if (b->size_ > a->size_) return flcc_bool(false);
    int off = a->size_ - b->size_;
    for (int i = 0; i < b->size_; ++i) {
        if (fl_str_tolower_ch((unsigned char) a->data_[off + i]) != fl_str_tolower_ch((unsigned char) b->data_[i])) return flcc_bool(false);
    }
    return flcc_bool(true);
}
static CVar fl_str_icontains(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 2) FakeluaThrowError((State *) s, "bad argument to 'string.icontains'");
    VarString *a = fl_check_str(s, m->vars[0], "icontains");
    VarString *b = fl_check_str(s, m->vars[1], "icontains");
    if (b->size_ == 0) return flcc_bool(true);
    if (b->size_ > a->size_) return flcc_bool(false);
    for (int i = 0; i <= a->size_ - b->size_; ++i) {
        bool ok = true;
        for (int j = 0; j < b->size_; ++j) {
            if (fl_str_tolower_ch((unsigned char) a->data_[i + j]) != fl_str_tolower_ch((unsigned char) b->data_[j])) { ok = false; break; }
        }
        if (ok) return flcc_bool(true);
    }
    return flcc_bool(false);
}

static CVar fl_str_dump(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1 || m->vars[0].type_ != VAR_CLOSURE || !cvar_cl(m->vars[0])) {
        FakeluaThrowError((State *) s, "bad argument #1 to 'string.dump' (function expected)");
    }
    VarClosure *fn = cvar_cl(m->vars[0]);
    StrBuf payload;
    payload.init_cap(64);
    payload.append_n("\x1bLua", 4);
    payload.push_char((char) fn->upvalue_count);
    payload.push_char((char) fn->expected_arg_count);
    payload.push_char(fn->is_vararg ? 1 : 0);

    for (int i = 0; i < fn->upvalue_count; ++i) {
        if (fn->upvalues[i]) {
            CVar uv = *fn->upvalues[i];
            payload.push_char((char) uv.type_);
            if (uv.type_ == VAR_INT) {
                int64_t v = cvar_i(uv);
                payload.append_n((const char *) &v, 8);
            } else if (uv.type_ == VAR_FLOAT) {
                double v = cvar_f(uv);
                payload.append_n((const char *) &v, 8);
            } else if (uv.type_ == VAR_BOOL) {
                payload.push_char(cvar_b(uv) ? 1 : 0);
            } else if (uv.type_ == VAR_STRING) {
                VarString *vs = cvar_s(uv);
                uint32_t slen = vs ? (uint32_t) vs->size_ : 0u;
                payload.append_n((const char *) &slen, 4);
                if (vs && slen > 0) payload.append_n(vs->data_, (size_t) slen);
            } else if (uv.type_ != VAR_NIL) {
                payload.destroy();
                FakeluaThrowError((State *) s, "string.dump: cannot dump upvalue of non-scalar type");
            }
        } else {
            payload.push_char((char) VAR_NIL);
        }
    }

    if (fn->func_ptr == (void *) 0 && (uintptr_t) fn->code_str > 5) {
        payload.append(fn->code_str);
    }

    CVar res = flcc_string(s, payload.data, (int) payload.len);
    payload.destroy();
    return res;
}

void fl_register_lib_string(FakeluaState *s) {
    CVar t = flcc_get_global(s, "string");
    if (t.type_ != VAR_TABLE) t = fl_table_new(s);
    VarTable *st = cvar_t(t);
    fl_table_rawset(s, st, fl_make_cstr(s, "len"), fl_make_native_closure(s, fl_str_len));
    fl_table_rawset(s, st, fl_make_cstr(s, "lower"), fl_make_native_closure(s, fl_str_lower));
    fl_table_rawset(s, st, fl_make_cstr(s, "upper"), fl_make_native_closure(s, fl_str_upper));
    fl_table_rawset(s, st, fl_make_cstr(s, "reverse"), fl_make_native_closure(s, fl_str_reverse));
    fl_table_rawset(s, st, fl_make_cstr(s, "rep"), fl_make_native_closure(s, fl_str_rep));
    fl_table_rawset(s, st, fl_make_cstr(s, "byte"), fl_make_native_closure(s, fl_str_byte));
    fl_table_rawset(s, st, fl_make_cstr(s, "char"), fl_make_native_closure(s, fl_str_char));
    fl_table_rawset(s, st, fl_make_cstr(s, "find"), fl_make_native_closure(s, fl_str_find));
    fl_table_rawset(s, st, fl_make_cstr(s, "match"), fl_make_native_closure(s, fl_str_match));
    fl_table_rawset(s, st, fl_make_cstr(s, "gmatch"), fl_make_native_closure(s, fl_str_gmatch));
    fl_table_rawset(s, st, fl_make_cstr(s, "gsub"), fl_make_native_closure(s, fl_str_gsub));
    fl_table_rawset(s, st, fl_make_cstr(s, "format"), fl_make_native_closure(s, fl_str_format));
    fl_table_rawset(s, st, fl_make_cstr(s, "dump"), fl_make_native_closure(s, fl_str_dump));
    fl_table_rawset(s, st, fl_make_cstr(s, "pack"), fl_make_native_closure(s, fl_str_pack));
    fl_table_rawset(s, st, fl_make_cstr(s, "unpack"), fl_make_native_closure(s, fl_str_unpack));
    fl_table_rawset(s, st, fl_make_cstr(s, "packsize"), fl_make_native_closure(s, fl_str_packsize));
    fl_table_rawset(s, st, fl_make_cstr(s, "compare"), fl_make_native_closure(s, fl_str_compare));
    fl_table_rawset(s, st, fl_make_cstr(s, "lt"), fl_make_native_closure(s, fl_str_lt));
    fl_table_rawset(s, st, fl_make_cstr(s, "le"), fl_make_native_closure(s, fl_str_le));
    fl_table_rawset(s, st, fl_make_cstr(s, "gt"), fl_make_native_closure(s, fl_str_gt));
    fl_table_rawset(s, st, fl_make_cstr(s, "ge"), fl_make_native_closure(s, fl_str_ge));
    fl_table_rawset(s, st, fl_make_cstr(s, "charpattern"), flcc_string(s, "[\x00-\x7f\xc2-\xf4][\x80-\xbf]*", 14));
    fl_table_rawset(s, st, fl_make_cstr(s, "trim"), fl_make_native_closure(s, fl_str_trim));
    fl_table_rawset(s, st, fl_make_cstr(s, "trim_left"), fl_make_native_closure(s, fl_str_trim_left));
    fl_table_rawset(s, st, fl_make_cstr(s, "trim_right"), fl_make_native_closure(s, fl_str_trim_right));
    fl_table_rawset(s, st, fl_make_cstr(s, "split"), fl_make_native_closure(s, fl_str_split));
    fl_table_rawset(s, st, fl_make_cstr(s, "join"), fl_make_native_closure(s, fl_str_join));
    fl_table_rawset(s, st, fl_make_cstr(s, "starts_with"), fl_make_native_closure(s, fl_str_starts_with));
    fl_table_rawset(s, st, fl_make_cstr(s, "ends_with"), fl_make_native_closure(s, fl_str_ends_with));
    fl_table_rawset(s, st, fl_make_cstr(s, "contains"), fl_make_native_closure(s, fl_str_contains));
    fl_table_rawset(s, st, fl_make_cstr(s, "replace"), fl_make_native_closure(s, fl_str_replace));
    fl_table_rawset(s, st, fl_make_cstr(s, "iequals"), fl_make_native_closure(s, fl_str_iequals));
    fl_table_rawset(s, st, fl_make_cstr(s, "icontains"), fl_make_native_closure(s, fl_str_icontains));
    fl_table_rawset(s, st, fl_make_cstr(s, "istarts_with"), fl_make_native_closure(s, fl_str_istarts_with));
    fl_table_rawset(s, st, fl_make_cstr(s, "iends_with"), fl_make_native_closure(s, fl_str_iends_with));
    flcc_set_global(s, "string", t);
}
