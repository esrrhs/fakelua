// Shared helpers for fakecc_port/src/libs/* modules.
package main;

typedef struct FlKV {
    CVar key;
    CVar val;
} FlKV;

FlKV *fl_collect_kvs(VarTable *t, int *out_count) {
    *out_count = 0;
    if (!t) return (FlKV *) 0;
    int cap = 16;
    int cnt = 0;
    FlKV *arr = (FlKV *) malloc((size_t) cap * sizeof(FlKV));
    for (uint32_t i = 0; i < t->arr_size_; ++i) {
        CVar v = t->arr_[i];
        if (v.type_ == VAR_NIL) continue;
        if (cnt >= cap) {
            cap *= 2;
            arr = (FlKV *) realloc(arr, (size_t) cap * sizeof(FlKV));
        }
        arr[cnt].key = flcc_int((int64_t) i + 1);
        arr[cnt].val = v;
        cnt++;
    }
    if (t->bucket_count_ == 0) {
        for (uint32_t i = 0; i < t->count_; ++i) {
            CVar k = ((VarEntry *) &t->quick_data_[i])->key;
            CVar v = ((VarEntry *) &t->quick_data_[i])->val;
            if (k.type_ == VAR_NIL || v.type_ == VAR_NIL) continue;
            if (cnt >= cap) {
                cap *= 2;
                arr = (FlKV *) realloc(arr, (size_t) cap * sizeof(FlKV));
            }
            arr[cnt].key = k;
            arr[cnt].val = v;
            cnt++;
        }
    } else {
        for (uint32_t i = 0; i < t->count_; ++i) {
            TableNode *node = &t->nodes_[t->active_list_[i]];
            CVar k = node->entry.key;
            CVar v = node->entry.val;
            if (k.type_ == VAR_NIL || v.type_ == VAR_NIL) continue;
            if (cnt >= cap) {
                cap *= 2;
                arr = (FlKV *) realloc(arr, (size_t) cap * sizeof(FlKV));
            }
            arr[cnt].key = k;
            arr[cnt].val = v;
            cnt++;
        }
    }
    *out_count = cnt;
    return arr;
}

void fl_sort_kvs_by_int(FlKV *kvs, int n) {
    for (int i = 1; i < n; ++i) {
        FlKV cur = kvs[i];
        int64_t ck = cvar_i(cur.key);
        int j = i - 1;
        while (j >= 0 && cvar_i(kvs[j].key) > ck) {
            kvs[j + 1] = kvs[j];
            j--;
        }
        kvs[j + 1] = cur;
    }
}

void fl_table_set_fn(FakeluaState *s, CVar tbl, const char *name, FakeluaCFunc fn) {
    fl_table_rawset(s, cvar_t(tbl), fl_make_cstr(s, name), fl_make_native_closure(s, fn));
}

void fl_table_set_str(FakeluaState *s, CVar tbl, const char *key, const char *val, int len) {
    fl_table_rawset(s, cvar_t(tbl), fl_make_cstr(s, key), flcc_string(s, val, len));
}

void fl_table_set_cstr(FakeluaState *s, CVar tbl, const char *key, const char *val) {
    fl_table_rawset(s, cvar_t(tbl), fl_make_cstr(s, key), fl_make_cstr(s, val ? val : ""));
}

void fl_table_set_int(FakeluaState *s, CVar tbl, const char *key, int64_t val) {
    fl_table_rawset(s, cvar_t(tbl), fl_make_cstr(s, key), flcc_int(val));
}

CVar fl_table_get_cstr(FakeluaState *s, CVar tbl, const char *key) {
    if (tbl.type_ != VAR_TABLE || !cvar_t(tbl)) return flcc_nil();
    return fl_table_rawget(cvar_t(tbl), fl_make_cstr(s, key));
}

const char *fl_cvar_str_ptr(FakeluaState *s, CVar v, int *out_len) {
    if (!out_len) return fl_cvar_cstr(s, v, (int *) 0);
    if (v.type_ == VAR_STRING && cvar_s(v)) {
        VarString *vs = cvar_s(v);
        *out_len = (int) vs->size_;
        return vs->data_;
    }
    CVar sv = fl_value_to_string(s, v);
    if (sv.type_ == VAR_STRING && cvar_s(sv)) {
        VarString *vs = cvar_s(sv);
        *out_len = (int) vs->size_;
        return vs->data_;
    }
    *out_len = 0;
    return "";
}

const char *fl_check_str_arg(FakeluaState *s, CVar args_multi, int idx, const char *fn_name, int *out_len) {
    CVar v = flcc_arg(args_multi, idx);
    if (v.type_ != VAR_STRING && v.type_ != VAR_INT && v.type_ != VAR_FLOAT) {
        char msg[256];
        snprintf(msg, sizeof(msg), "bad argument #%d to '%s' (string expected)", idx + 1, fn_name);
        FakeluaThrowError((State *) s, msg);
    }
    return fl_cvar_str_ptr(s, v, out_len);
}

CVar fl_make_multi2(FakeluaState *s, CVar a, CVar b) {
    CVar res = FakeluaAllocMultiCVar((State *) s, 2);
    VarMulti *m = cvar_m(res);
    m->vars[0] = a;
    m->vars[1] = b;
    return res;
}

CVar fl_make_multi3(FakeluaState *s, CVar a, CVar b, CVar c) {
    CVar res = FakeluaAllocMultiCVar((State *) s, 3);
    VarMulti *m = cvar_m(res);
    m->vars[0] = a;
    m->vars[1] = b;
    m->vars[2] = c;
    return res;
}

CVar fl_parse_scalar_val(FakeluaState *s, const char *str, int len) {
    if (len == 4 && memcmp(str, "true", 4) == 0) return flcc_bool(true);
    if (len == 5 && memcmp(str, "false", 5) == 0) return flcc_bool(false);
    if (len > 0 && len < 64) {
        char buf[64];
        memcpy(buf, str, (size_t) len);
        buf[len] = 0;
        if (buf[0] != ' ' && buf[0] != '\t' && buf[len - 1] != ' ' && buf[len - 1] != '\t') {
            char *endp = (char *) 0;
            long long iv = strtoll(buf, &endp, 10);
            if (endp && *endp == 0 && endp != buf) {
                bool all_digits = true;
                int start = (buf[0] == '+' || buf[0] == '-') ? 1 : 0;
                if (start == len) all_digits = false;
                for (int i = start; i < len; ++i) {
                    if (buf[i] < '0' || buf[i] > '9') { all_digits = false; break; }
                }
                if (all_digits) return flcc_int((int64_t) iv);
            }
            char *fend = (char *) 0;
            double dv = strtod(buf, &fend);
            if (fend && *fend == 0 && fend != buf) {
                bool has_digit = false;
                for (int i = 0; i < len; ++i) {
                    if (buf[i] >= '0' && buf[i] <= '9') { has_digit = true; break; }
                }
                if (has_digit && !(dv != dv)) return flcc_float(dv);
            }
        }
    }
    return flcc_string(s, str, len);
}

void fl_sort_kvs_by_key_str(FakeluaState *s, FlKV *kvs, int n) {
    for (int i = 1; i < n; ++i) {
        FlKV cur = kvs[i];
        int clen = 0;
        const char *cs = fl_cvar_str_ptr(s, cur.key, &clen);
        int j = i - 1;
        while (j >= 0) {
            int jlen = 0;
            const char *js = fl_cvar_str_ptr(s, kvs[j].key, &jlen);
            int mlen = jlen < clen ? jlen : clen;
            int cmp = memcmp(js, cs, (size_t) mlen);
            if (cmp == 0) cmp = jlen - clen;
            if (cmp <= 0) break;
            kvs[j + 1] = kvs[j];
            j--;
        }
        kvs[j + 1] = cur;
    }
}

void fl_register_lib_json(FakeluaState *s);
void fl_register_lib_csv(FakeluaState *s);
void fl_register_lib_ini(FakeluaState *s);
void fl_register_lib_toml(FakeluaState *s);
void fl_register_lib_url(FakeluaState *s);
void fl_register_lib_xml(FakeluaState *s);
void fl_register_lib_yaml(FakeluaState *s);
void fl_register_lib_log(FakeluaState *s);
void fl_register_lib_random(FakeluaState *s);
void fl_register_lib_event(FakeluaState *s);
void fl_register_lib_timer(FakeluaState *s);
void fl_register_lib_runtime(FakeluaState *s);
void fl_register_lib_container(FakeluaState *s);
void fl_register_lib_process(FakeluaState *s);
void fl_register_lib_compress(FakeluaState *s);
void fl_register_lib_crypto(FakeluaState *s);
void fl_register_lib_serialize(FakeluaState *s);
void fl_register_lib_protobuf(FakeluaState *s);
void fl_register_lib_sqlite(FakeluaState *s);
void fl_register_lib_net(FakeluaState *s);
void fl_register_lib_http(FakeluaState *s);
void fl_register_lib_redis(FakeluaState *s);
void fl_register_lib_mysql(FakeluaState *s);

void fl_register_all_libs(FakeluaState *s) {
    fl_register_lib_json(s);
    fl_register_lib_csv(s);
    fl_register_lib_ini(s);
    fl_register_lib_toml(s);
    fl_register_lib_url(s);
    fl_register_lib_xml(s);
    fl_register_lib_yaml(s);
    fl_register_lib_log(s);
    fl_register_lib_random(s);
    fl_register_lib_event(s);
    fl_register_lib_timer(s);
    fl_register_lib_runtime(s);
    fl_register_lib_container(s);
    fl_register_lib_process(s);
    fl_register_lib_compress(s);
    fl_register_lib_crypto(s);
    fl_register_lib_serialize(s);
    fl_register_lib_protobuf(s);
    fl_register_lib_sqlite(s);
    fl_register_lib_net(s);
    fl_register_lib_http(s);
    fl_register_lib_redis(s);
    fl_register_lib_mysql(s);
}
