// Lua 5.4 table standard library extensions (remove, move, pack, sort) in FakeCC .cpp dialect.
package main;

static CVar fl_table_remove(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1 || m->vars[0].type_ != VAR_TABLE || !cvar_t(m->vars[0])) {
        FakeluaThrowError((State *) s, "bad argument #1 to 'table.remove' (table expected)");
    }
    VarTable *t = cvar_t(m->vars[0]);
    int64_t len = fl_table_rawlen(t);
    int64_t pos = len;
    if (m->count >= 2 && m->vars[1].type_ != VAR_NIL) {
        pos = fl_m_int(s, m->vars[1], "table.remove");
        if (pos != len && (pos < 1 || pos > len + 1)) {
            FakeluaThrowError((State *) s, "bad argument #2 to 'table.remove' (position out of bounds)");
        }
    }
    if (len == 0 && (pos == 0 || pos == 1)) return flcc_nil();
    if (pos == len + 1) return flcc_nil();
    CVar removed = fl_table_rawget(t, flcc_int(pos));
    for (int64_t i = pos; i < len; ++i) {
        fl_table_rawset(s, t, flcc_int(i), fl_table_rawget(t, flcc_int(i + 1)));
    }
    fl_table_rawset(s, t, flcc_int(len), flcc_nil());
    return removed;
}

static CVar fl_table_move(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 4 || m->vars[0].type_ != VAR_TABLE) {
        FakeluaThrowError((State *) s, "bad argument to 'table.move'");
    }
    CVar a1 = m->vars[0];
    int64_t f = fl_m_int(s, m->vars[1], "table.move");
    int64_t e = fl_m_int(s, m->vars[2], "table.move");
    int64_t t_idx = fl_m_int(s, m->vars[3], "table.move");
    CVar a2 = (m->count >= 5 && m->vars[4].type_ != VAR_NIL) ? m->vars[4] : a1;
    if (a2.type_ != VAR_TABLE) FakeluaThrowError((State *) s, "bad argument #5 to 'table.move' (table expected)");
    if (e >= f) {
        uint64_t span = (uint64_t) e - (uint64_t) f;
        if (span >= 9223372036854775807ULL) {
            FakeluaThrowError((State *) s, "too many elements to move");
        }
        int64_t n = (int64_t) span + 1;
        if (t_idx > 9223372036854775807LL - (int64_t) span) {
            FakeluaThrowError((State *) s, "destination wrap around");
        }
        if (t_idx > e || t_idx <= f || cvar_t(a1) != cvar_t(a2)) {
            for (int64_t i = 0; i < n; ++i) {
                CVar v = FakeluaMetaGetTable((State *) s, a1, flcc_int(f + i));
                FakeluaMetaSetTable((State *) s, a2, flcc_int(t_idx + i), v);
            }
        } else {
            for (int64_t i = n - 1; i >= 0; --i) {
                CVar v = FakeluaMetaGetTable((State *) s, a1, flcc_int(f + i));
                FakeluaMetaSetTable((State *) s, a2, flcc_int(t_idx + i), v);
            }
        }
    }
    return a2;
}

static CVar fl_table_pack(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    CVar t = fl_table_new(s);
    int n = m ? (int) m->count : 0;
    for (int i = 0; i < n; ++i) {
        fl_table_rawset(s, cvar_t(t), flcc_int((int64_t) i + 1), m->vars[i]);
    }
    fl_table_rawset(s, cvar_t(t), fl_make_cstr(s, "n"), flcc_int((int64_t) n));
    return t;
}

static bool fl_sort_less(FakeluaState *s, CVar comp, CVar a, CVar b) {
    if (comp.type_ != VAR_NIL) {
        CVar ca[2];
        ca[0] = a;
        ca[1] = b;
        return fl_is_truthy(fl_unwrap_single(FakeluaCallClosureHost((State *) s, comp, 2, ca)));
    }
    if (a.type_ == VAR_INT && b.type_ == VAR_INT) return cvar_i(a) < cvar_i(b);
    if ((a.type_ == VAR_INT || a.type_ == VAR_FLOAT) && (b.type_ == VAR_INT || b.type_ == VAR_FLOAT)) {
        double da = a.type_ == VAR_INT ? (double) cvar_i(a) : cvar_f(a);
        double db = b.type_ == VAR_INT ? (double) cvar_i(b) : cvar_f(b);
        if (da != da || db != db) FakeluaThrowError((State *) s, "invalid order function for sorting (NaN)");
        return fl_m_lt(s, a, b);
    }
    if (a.type_ == VAR_TABLE || b.type_ == VAR_TABLE) {
        CVar mm = fl_get_mm(s, a, "__lt");
        if (mm.type_ == VAR_NIL) mm = fl_get_mm(s, b, "__lt");
        if (mm.type_ != VAR_NIL) {
            CVar cargs[2]; cargs[0] = a; cargs[1] = b;
            return fl_is_truthy(fl_unwrap_single(FakeluaCallClosureHost((State *) s, mm, 2, cargs)));
        }
    }
    if (((a.type_ == VAR_INT || a.type_ == VAR_FLOAT) && b.type_ == VAR_STRING) ||
        (a.type_ == VAR_STRING && (b.type_ == VAR_INT || b.type_ == VAR_FLOAT))) {
        bool ai = false, bi = false; int64_t aiv = 0, biv = 0; double afv = 0.0, bfv = 0.0;
        CVar na = a, nb = b;
        if (a.type_ == VAR_STRING && fl_m_try_str_num(s, a, &ai, &aiv, &afv)) na = ai ? flcc_int(aiv) : flcc_float(afv);
        if (b.type_ == VAR_STRING && fl_m_try_str_num(s, b, &bi, &biv, &bfv)) nb = bi ? flcc_int(biv) : flcc_float(bfv);
        if ((na.type_ == VAR_INT || na.type_ == VAR_FLOAT) && (nb.type_ == VAR_INT || nb.type_ == VAR_FLOAT)) {
            return fl_m_lt(s, na, nb);
        }
    }
    if (a.type_ == VAR_STRING && b.type_ == VAR_STRING && cvar_s(a) && cvar_s(b)) {
        VarString *sa = cvar_s(a);
        VarString *sb = cvar_s(b);
        int minl = sa->size_ < sb->size_ ? sa->size_ : sb->size_;
        int cmp = memcmp(sa->data_, sb->data_, (size_t) minl);
        if (cmp != 0) return cmp < 0;
        return sa->size_ < sb->size_;
    }
    return fl_is_truthy(FakeluaMetaLt((State *) s, a, b));
}

static void fl_qsort_arr(FakeluaState *s, CVar comp, CVar *arr, int lo, int hi) {
    while (lo < hi) {
        int mid = lo + (hi - lo) / 2;
        if (fl_sort_less(s, comp, arr[mid], arr[lo])) { CVar t = arr[lo]; arr[lo] = arr[mid]; arr[mid] = t; }
        if (fl_sort_less(s, comp, arr[hi], arr[lo])) { CVar t = arr[lo]; arr[lo] = arr[hi]; arr[hi] = t; }
        if (fl_sort_less(s, comp, arr[hi], arr[mid])) { CVar t = arr[mid]; arr[mid] = arr[hi]; arr[hi] = t; }
        CVar pivot = arr[mid];
        int i = lo;
        int j = hi;
        while (i <= j) {
            while (fl_sort_less(s, comp, arr[i], pivot)) i++;
            while (fl_sort_less(s, comp, pivot, arr[j])) j--;
            if (i <= j) {
                CVar tmp = arr[i];
                arr[i] = arr[j];
                arr[j] = tmp;
                i++;
                j--;
            }
        }
        if (j - lo < hi - i) {
            if (lo < j) fl_qsort_arr(s, comp, arr, lo, j);
            lo = i;
        } else {
            if (i < hi) fl_qsort_arr(s, comp, arr, i, hi);
            hi = j;
        }
    }
}

static CVar fl_table_sort(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1 || m->vars[0].type_ != VAR_TABLE) {
        FakeluaThrowError((State *) s, "bad argument #1 to 'table.sort' (table expected)");
    }
    CVar tbl = m->vars[0];
    CVar comp = (m->count >= 2) ? m->vars[1] : flcc_nil();
    int64_t n = fl_table_rawlen(cvar_t(tbl));
    if (n <= 1) return flcc_nil();
    CVar *arr = (CVar *) malloc((size_t) n * sizeof(CVar));
    for (int64_t i = 0; i < n; ++i) {
        arr[i] = fl_table_rawget(cvar_t(tbl), flcc_int(i + 1));
    }
    fl_qsort_arr(s, comp, arr, 0, (int) n - 1);
    for (int64_t i = 0; i < n; ++i) {
        fl_table_rawset(s, cvar_t(tbl), flcc_int(i + 1), arr[i]);
    }
    free(arr);
    return flcc_nil();
}

static CVar fl_tbl_create(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1) FakeluaThrowError((State *) s, "bad argument #1 to 'table.create' (number expected)");
    int64_t nseq = fl_m_int(s, m->vars[0], "table.create");
    if (nseq > 10000000) FakeluaThrowError((State *) s, "bad argument #1 to 'table.create' (out of range)");
    if (nseq <= 0) return fl_table_new(s);
    CVar tbl = fl_table_new(s);
    if (m->count >= 2 && m->vars[1].type_ != VAR_NIL) {
        VarTable *t = cvar_t(tbl);
        CVar defv = m->vars[1];
        for (int64_t i = 1; i <= nseq; ++i) {
            fl_table_rawset(s, t, flcc_int(i), defv);
        }
    }
    return tbl;
}

void fl_register_lib_table(FakeluaState *s) {
    CVar t = flcc_get_global(s, "table");
    if (t.type_ != VAR_TABLE) t = fl_table_new(s);
    VarTable *tt = cvar_t(t);
    fl_table_rawset(s, tt, fl_make_cstr(s, "remove"), fl_make_native_closure(s, fl_table_remove));
    fl_table_rawset(s, tt, fl_make_cstr(s, "move"), fl_make_native_closure(s, fl_table_move));
    fl_table_rawset(s, tt, fl_make_cstr(s, "pack"), fl_make_native_closure(s, fl_table_pack));
    fl_table_rawset(s, tt, fl_make_cstr(s, "sort"), fl_make_native_closure(s, fl_table_sort));
    fl_table_rawset(s, tt, fl_make_cstr(s, "create"), fl_make_native_closure(s, fl_tbl_create));
    flcc_set_global(s, "table", t);
}
