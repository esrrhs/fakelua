// Lua 5.4 package / require / load / loadfile / dofile in FakeCC .cpp dialect.
package main;
static VarString *fl_pkg_touch_vs(CVar v) { return cvar_s(v); }


static CVar fl_make_chunk_closure(FakeluaState *s, void *entry_ptr) {
    VarClosure *cl = (VarClosure *) FakeluaAlloc((State *) s, sizeof(VarClosure), true);
    cl->func_ptr = entry_ptr;
    cl->upvalue_count = 0;
    cl->expected_arg_count = 0;
    cl->is_vararg = false;
    cl->code_str = (const char *) (uintptr_t) 2; // JIT_GCC tag (matches c_runtime_cov.h FlClosureTagForJit(1))
    return cvar_from_cl(cl);
}

static CVar fl_bi_load(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1 || m->vars[0].type_ != VAR_STRING || !cvar_s(m->vars[0])) {
        FakeluaThrowError((State *) s, "bad argument #1 to 'load' (string expected)");
    }
    const char *code = fl_cvar_cstr(s, m->vars[0], (int *) 0);
    const char *name = (m->count >= 2 && m->vars[1].type_ == VAR_STRING && cvar_s(m->vars[1]))
                           ? fl_cvar_cstr(s, m->vars[1], (int *) 0) : "=(load)";
    void *saved_entry = s->entry_fn;
    int rc = flcc_compile_string(s, code, name, false);
    void *new_entry = s->entry_fn;
    s->entry_fn = saved_entry;
    if (rc != 0 || !new_entry) {
        CVar res = FakeluaAllocMultiCVar((State *) s, 2);
        cvar_m(res)->vars[0] = flcc_nil();
        cvar_m(res)->vars[1] = fl_make_cstr(s, s->last_error);
        return res;
    }
    return fl_make_chunk_closure(s, new_entry);
}

static CVar fl_bi_loadfile(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1 || m->vars[0].type_ != VAR_STRING || !cvar_s(m->vars[0])) {
        FakeluaThrowError((State *) s, "bad argument #1 to 'loadfile' (string expected)");
    }
    const char *path = fl_cvar_cstr(s, m->vars[0], (int *) 0);
    void *saved_entry = s->entry_fn;
    int rc = flcc_compile_file(s, path, false);
    void *new_entry = s->entry_fn;
    s->entry_fn = saved_entry;
    if (rc != 0 || !new_entry) {
        CVar res = FakeluaAllocMultiCVar((State *) s, 2);
        cvar_m(res)->vars[0] = flcc_nil();
        cvar_m(res)->vars[1] = fl_make_cstr(s, s->last_error);
        return res;
    }
    return fl_make_chunk_closure(s, new_entry);
}

static CVar fl_bi_dofile(VarClosure *cl, CVar args) {
    FakeluaState *s = g_active_state;
    CVar fn = fl_bi_loadfile(cl, args);
    if (fn.type_ == VAR_MULTI) {
        CVar err = cvar_m(fn)->vars[1];
        fl_throw_val(s, err, "dofile failed");
    }
    return FakeluaCallClosureHost((State *) s, fn, 0, (const CVar *) 0);
}

static CVar fl_pkg_searchpath(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 2 || m->vars[0].type_ != VAR_STRING || m->vars[1].type_ != VAR_STRING) {
        FakeluaThrowError((State *) s, "bad argument to 'package.searchpath'");
    }
    const char *mod = fl_cvar_cstr(s, m->vars[0], (int *) 0);
    const char *path = fl_cvar_cstr(s, m->vars[1], (int *) 0);
    char sep = (m->count >= 3 && m->vars[2].type_ == VAR_STRING && cvar_s(m->vars[2])->size_ > 0)
                   ? cvar_s(m->vars[2])->data_[0] : '.';
    char rep = (m->count >= 4 && m->vars[3].type_ == VAR_STRING && cvar_s(m->vars[3])->size_ > 0)
                   ? cvar_s(m->vars[3])->data_[0] : '/';
    StrBuf mod_rep;
    mod_rep.init();
    for (int i = 0; mod[i]; ++i) {
        mod_rep.push_char(mod[i] == sep ? rep : mod[i]);
    }
    const char *p = path;
    while (*p) {
        const char *semi = strchr(p, ';');
        size_t plen = semi ? (size_t) (semi - p) : strlen(p);
        StrBuf cand;
        cand.init();
        for (size_t i = 0; i < plen; ++i) {
            if (p[i] == '?') cand.append_n(mod_rep.data, mod_rep.len);
            else cand.push_char(p[i]);
        }
        FILE *fp = fopen(cand.data, "r");
        if (fp) {
            fclose(fp);
            CVar res = flcc_string(s, cand.data, (int) cand.len);
            cand.destroy();
            mod_rep.destroy();
            return res;
        }
        cand.destroy();
        if (!semi) break;
        p = semi + 1;
    }
    mod_rep.destroy();
    CVar res = FakeluaAllocMultiCVar((State *) s, 2);
    cvar_m(res)->vars[0] = flcc_nil();
    cvar_m(res)->vars[1] = fl_make_cstr(s, "module not found");
    return res;
}

static CVar fl_bi_require(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state; VarMulti *m = cvar_m(args);
    if (!m || m->count < 1 || m->vars[0].type_ != VAR_STRING || !cvar_s(m->vars[0])) {
        FakeluaThrowError((State *) s, "bad argument #1 to 'require' (string expected)");
    }
    CVar name_v = m->vars[0];
    CVar pkg = flcc_get_global(s, "package");
    CVar loaded = fl_table_rawget(cvar_t(pkg), fl_make_cstr(s, "loaded"));
    CVar existing = fl_table_rawget(cvar_t(loaded), name_v);
    if (fl_is_truthy(existing)) return existing;

    // Check package.preload
    CVar preload = fl_table_rawget(cvar_t(pkg), fl_make_cstr(s, "preload"));
    CVar loader = fl_table_rawget(cvar_t(preload), name_v);
    CVar found_path = flcc_nil();
    if (loader.type_ == VAR_NIL) {
        CVar path_v = fl_table_rawget(cvar_t(pkg), fl_make_cstr(s, "path"));
        CVar sp_args = FakeluaAllocMultiCVar((State *) s, 2);
        cvar_m(sp_args)->vars[0] = name_v;
        cvar_m(sp_args)->vars[1] = path_v;
        CVar sp = fl_pkg_searchpath(cl, sp_args);
        if (sp.type_ == VAR_STRING) {
            found_path = sp;
            CVar lf_args = FakeluaAllocMultiCVar((State *) s, 1);
            cvar_m(lf_args)->vars[0] = sp;
            loader = fl_bi_loadfile(cl, lf_args);
            if (loader.type_ == VAR_MULTI) {
                fl_throw_val(s, cvar_m(loader)->vars[1], "require loadfile failed");
            }
        }
    }
    if (loader.type_ == VAR_NIL) {
        char msg[256];
        snprintf(msg, sizeof(msg), "module '%s' not found", fl_cvar_cstr(s, name_v, (int *) 0));
        FakeluaThrowError((State *) s, msg);
    }
    CVar call_a[2];
    call_a[0] = name_v;
    call_a[1] = found_path;
    CVar ret = fl_unwrap_single(FakeluaCallClosureHost((State *) s, loader, 2, call_a));
    if (ret.type_ == VAR_NIL) ret = flcc_bool(true);
    fl_table_rawset(s, cvar_t(loaded), name_v, ret);
    return ret;
}

void fl_register_lib_package(FakeluaState *s) {
    CVar pkg = fl_table_new(s);
    VarTable *pt = cvar_t(pkg);
    CVar loaded = fl_table_new(s);
    CVar preload = fl_table_new(s);
    fl_table_rawset(s, cvar_t(loaded), fl_make_cstr(s, "_G"), s->globals);
    fl_table_rawset(s, cvar_t(loaded), fl_make_cstr(s, "math"), flcc_get_global(s, "math"));
    fl_table_rawset(s, cvar_t(loaded), fl_make_cstr(s, "table"), flcc_get_global(s, "table"));
    fl_table_rawset(s, cvar_t(loaded), fl_make_cstr(s, "string"), flcc_get_global(s, "string"));
    fl_table_rawset(s, cvar_t(loaded), fl_make_cstr(s, "utf8"), flcc_get_global(s, "utf8"));
    fl_table_rawset(s, cvar_t(loaded), fl_make_cstr(s, "os"), flcc_get_global(s, "os"));
    fl_table_rawset(s, cvar_t(loaded), fl_make_cstr(s, "io"), flcc_get_global(s, "io"));
    fl_table_rawset(s, cvar_t(loaded), fl_make_cstr(s, "package"), pkg);

    fl_table_rawset(s, pt, fl_make_cstr(s, "loaded"), loaded);
    fl_table_rawset(s, pt, fl_make_cstr(s, "preload"), preload);
    fl_table_rawset(s, pt, fl_make_cstr(s, "path"), fl_make_cstr(s, "./?.lua;./?/init.lua"));
    fl_table_rawset(s, pt, fl_make_cstr(s, "cpath"), fl_make_cstr(s, "./?.so"));
    fl_table_rawset(s, pt, fl_make_cstr(s, "config"), fl_make_cstr(s, "/\n;\n?\n!\n-\n"));
    fl_table_rawset(s, pt, fl_make_cstr(s, "searchpath"), fl_make_native_closure(s, fl_pkg_searchpath));

    flcc_set_global(s, "package", pkg);
    flcc_register_cfunc(s, "require", fl_bi_require);
    flcc_register_cfunc(s, "load", fl_bi_load);
    flcc_register_cfunc(s, "loadfile", fl_bi_loadfile);
    flcc_register_cfunc(s, "dofile", fl_bi_dofile);
}
