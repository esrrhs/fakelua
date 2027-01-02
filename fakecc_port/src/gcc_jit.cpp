// GCC JIT compilation, dlopen loading, and public embedding API execution.
package main;

typedef void *(*FlBindFn)(void *s, void *temp, void *constant, const char *file,
                          void *active_loc, const void *vm_ver, void *lua_frames,
                          int *lua_depth, const void *const_alloc);
typedef CVar (*FlEntryFn)(VarClosure *cl);

static int fl_run_gcc(const char *c_path, const char *so_path) {
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        char *argv[16];
        int i = 0;
        argv[i++] = (char *) "gcc";
        argv[i++] = (char *) "-shared";
        argv[i++] = (char *) "-fPIC";
        argv[i++] = (char *) "-O2";
        argv[i++] = (char *) "-Wno-unused-function";
        argv[i++] = (char *) "-Wno-unused-variable";
        argv[i++] = (char *) "-Wno-unused-but-set-variable";
        argv[i++] = (char *) c_path;
        argv[i++] = (char *) "-o";
        argv[i++] = (char *) so_path;
        argv[i++] = (char *) "-lm";
        argv[i++] = (char *) 0;
        execvp("gcc", argv);
        _exit(127);
    }
    int status = 0;
    if (waitpid(pid, &status, 0) < 0) return -1;
    return status;
}

static void fl_state_track_so(FakeluaState *s, void *handle, const char *so_path) {
    if (s->so_count >= s->so_cap) {
        int ncap = s->so_cap == 0 ? 8 : s->so_cap * 2;
        s->so_handles = (void **) realloc(s->so_handles, (size_t) ncap * sizeof(void *));
        s->so_paths = (char **) realloc(s->so_paths, (size_t) ncap * sizeof(char *));
        s->so_cap = ncap;
    }
    size_t plen = strlen(so_path);
    char *copy = (char *) malloc(plen + 1);
    memcpy(copy, so_path, plen + 1);
    s->so_handles[s->so_count] = handle;
    s->so_paths[s->so_count] = copy;
    s->so_count++;
}


// Port-only runtime tweak: keep deleted hash keys as tombstones (key retained, value nil)
// instead of swap-removing them, so next(t, k) on a key deleted during pairs() traversal
// stays a valid cursor (matches C++ fakelua / Lua behaviour).
static char *fl_find_n(char *hay, size_t hay_len, const char *needle, size_t needle_len) {
    if (needle_len == 0 || hay_len < needle_len) return (char *) 0;
    for (size_t i = 0; i + needle_len <= hay_len; ++i) {
        if (hay[i] == needle[0] && memcmp(hay + i, needle, needle_len) == 0) return hay + i;
    }
    return (char *) 0;
}

// Replace [from, to) in u with rep.
static void fl_buf_replace(StrBuf *u, size_t from, size_t to, const char *rep) {
    size_t rep_len = strlen(rep);
    size_t new_len = u->len - (to - from) + rep_len;
    if (new_len + 1 > u->cap) {
        while (u->cap < new_len + 1) u->cap *= 2;
        u->data = (char *) realloc(u->data, u->cap);
    }
    memmove(u->data + from + rep_len, u->data + to, u->len - to);
    memcpy(u->data + from, rep, rep_len);
    u->len = new_len;
    u->data[u->len] = 0;
}

static void fl_keep_hash_tombstones(StrBuf *u) {
    char *start = strstr(u->data, "static inline void FlHashSet(");
    if (!start) return;
    char *end = strstr(start, "\n}\n");
    if (!end) return;
    size_t s_off = (size_t) (start - u->data);
    size_t e_off = (size_t) (end - u->data);
    char pat[256];
    char rep[128];
    for (int i = 0; i < 7; ++i) {
        snprintf(pat, sizeof(pat), "if (tbl->count_ > %d) {\n                        tbl->quick_data_[%d] = tbl->quick_data_[tbl->count_ - 1];\n                    }\n                    tbl->count_--;", i + 1, i);
        snprintf(rep, sizeof(rep), "tbl->quick_data_[%d].val = (CVar){VAR_NIL};", i);
        char *base = u->data + s_off;
        char *f = fl_find_n(base, e_off - s_off, pat, strlen(pat));
        if (f) {
            size_t from = (size_t) (f - u->data);
            size_t plen = strlen(pat);
            size_t rlen = strlen(rep);
            fl_buf_replace(u, from, from + plen, rep);
            e_off = e_off - plen + rlen;
        }
    }
    {
        const char *p7 = "if (__eq) {\n                    tbl->count_--;";
        char *f = fl_find_n(u->data + s_off, e_off - s_off, p7, strlen(p7));
        if (f) {
            const char *r7 = "if (__eq) {\n                    tbl->quick_data_[7].val = (CVar){VAR_NIL};";
            size_t from = (size_t) (f - u->data);
            size_t plen = strlen(p7);
            fl_buf_replace(u, from, from + plen, r7);
            e_off = e_off - plen + strlen(r7);
        }
    }
    {
        const char *a_start = "if (curr->next != 0xFFFFFFFF) {";
        const char *a_end = "tbl->count_--;\n                    return;";
        char *f1 = fl_find_n(u->data + s_off, e_off - s_off, a_start, strlen(a_start));
        if (f1) {
            size_t o1 = (size_t) (f1 - u->data);
            char *f2 = fl_find_n(f1, e_off - o1, a_end, strlen(a_end));
            if (f2) {
                const char *ra = "curr->entry.val = (CVar){VAR_NIL};\n                    return;";
                size_t to = (size_t) (f2 - u->data) + strlen(a_end);
                fl_buf_replace(u, o1, to, ra);
                e_off = e_off - (to - o1) + strlen(ra);
            }
        }
        const char *b_start = "uint32_t pos = node->active_pos;";
        const char *b_end = "tbl->count_--;\n                        return;";
        char *g1 = fl_find_n(u->data + s_off, e_off - s_off, b_start, strlen(b_start));
        if (g1) {
            size_t o1 = (size_t) (g1 - u->data);
            char *g2 = fl_find_n(g1, e_off - o1, b_end, strlen(b_end));
            if (g2) {
                const char *rb = "node->entry.val = (CVar){VAR_NIL};\n                        return;";
                size_t to = (size_t) (g2 - u->data) + strlen(b_end);
                fl_buf_replace(u, o1, to, rb);
                e_off = e_off - (to - o1) + strlen(rb);
            }
        }
    }
}

int flcc_compile_string(FakeluaState *s, const char *code, const char *chunk_name, bool dump_c) {
    if (!s || !code) return -1;
    if (s->jit_ctx == 2 && !dump_c) {
        return fl_interp_compile_string(s, code, chunk_name);
    }
    if (!chunk_name) chunk_name = "<string>";
    s->last_error[0] = 0;
    s->entry_fn = (void *) 0;
    s->entry_interp_cl = flcc_nil();
    s->current_package[0] = 0;

    Lexer lex;
    lex.init(code, (int) strlen(code));
    AstPool pool;
    ast_pool_init(&pool);
    Parser parser;
    parser.init(&lex, &pool);

    AstBlock *root = parser.parse_block();
    if (lex.has_err) {
        snprintf(s->last_error, sizeof(s->last_error), "lex error (%s): %s", chunk_name, lex.err_msg);
        ast_pool_destroy(&pool);
        lex.destroy();
        return -1;
    }
    if (parser.has_err) {
        snprintf(s->last_error, sizeof(s->last_error), "parse error (%s): %s", chunk_name, parser.err_msg);
        ast_pool_destroy(&pool);
        lex.destroy();
        return -1;
    }

    CGen cg;
    cg.init();
    StrBuf c_unit;
    c_unit.init_cap(262144);
    cg.generate_c_unit(root, &c_unit);
    fl_keep_hash_tombstones(&c_unit);
    if (cg.has_err) {
        snprintf(s->last_error, sizeof(s->last_error), "compile error (%s): %s", chunk_name, cg.err_msg);
        c_unit.destroy();
        ast_pool_destroy(&pool);
        lex.destroy();
        cg.destroy();
        return -1;
    }
    if (cg.pkg_name[0]) {
        snprintf(s->current_package, sizeof(s->current_package), "%s", cg.pkg_name);
    }

    ast_pool_destroy(&pool);
    lex.destroy();
    cg.destroy();

    if (dump_c) {
        fwrite(c_unit.data, 1, c_unit.len, stdout);
        fflush(stdout);
        c_unit.destroy();
        return 0;
    }

    // Write temp .c file
    char c_tmpl[64];
    strcpy(c_tmpl, "/tmp/flcc_jit_XXXXXX");
    int fd = mkstemp(c_tmpl);
    if (fd < 0) {
        snprintf(s->last_error, sizeof(s->last_error), "failed to create temp file");
        c_unit.destroy();
        return -1;
    }
    close(fd);
    unlink(c_tmpl);

    char c_path[80];
    char so_path[80];
    snprintf(c_path, sizeof(c_path), "%s.c", c_tmpl);
    snprintf(so_path, sizeof(so_path), "%s.so", c_tmpl);

    FILE *fp = fopen(c_path, "wb");
    if (!fp) {
        snprintf(s->last_error, sizeof(s->last_error), "failed to open %s", c_path);
        c_unit.destroy();
        return -1;
    }
    fwrite(c_unit.data, 1, c_unit.len, fp);
    fclose(fp);
    c_unit.destroy();

    int status = fl_run_gcc(c_path, so_path);
    unlink(c_path);
    if (status != 0) {
        unlink(so_path);
        snprintf(s->last_error, sizeof(s->last_error), "gcc JIT compile failed (status=%d)", status);
        return -1;
    }

    void *handle = dlopen(so_path, FL_RTLD_NOW);
    if (!handle) {
        const char *err = dlerror();
        unlink(so_path);
        snprintf(s->last_error, sizeof(s->last_error), "dlopen failed: %s", err ? err : "unknown");
        return -1;
    }

    FlBindFn bind_fn = (FlBindFn) dlsym(handle, "__fakelua_bind");
    void *entry_fn = dlsym(handle, "__flcc_chunk_entry");
    if (!bind_fn || !entry_fn) {
        dlclose(handle);
        unlink(so_path);
        snprintf(s->last_error, sizeof(s->last_error), "dlsym failed for __fakelua_bind/__flcc_chunk_entry");
        return -1;
    }

    bind_fn((void *) s, (void *) &s->temp_heap, (void *) &s->const_heap,
            chunk_name, (void *) &s->active_loc, (const void *) &s->vm_version,
            (void *) s->lua_frames, &s->lua_depth, (const void *) &s->const_alloc);

    fl_state_track_so(s, handle, so_path);
    s->entry_fn = entry_fn;
    return 0;
}

int flcc_compile_file(FakeluaState *s, const char *path, bool dump_c) {
    if (!s || !path) return -1;
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        snprintf(s->last_error, sizeof(s->last_error), "cannot open file: %s", path);
        return -1;
    }
    fseek(fp, 0, FL_SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, FL_SEEK_SET);
    if (sz < 0) sz = 0;
    char *buf = (char *) malloc((size_t) sz + 1);
    if (sz > 0) {
        size_t got = fread(buf, 1, (size_t) sz, fp);
        buf[got] = 0;
    } else {
        buf[0] = 0;
    }
    fclose(fp);
    int rc = flcc_compile_string(s, buf, path, dump_c);
    free(buf);
    return rc;
}

int flcc_run_chunk(FakeluaState *s, CVar *out_ret) {
    if (!s) return -1;
    bool use_interp = (s->jit_ctx == 2 && s->entry_interp_cl.type_ == VAR_CLOSURE);
    if (!use_interp && !s->entry_fn) return -1;
    FakeluaState *prev = g_active_state;
    g_active_state = s;

    ErrorFrame *ef = &s->err_stack[s->err_depth++];
    ef->saved_lua_depth = s->lua_depth;
    ef->saved_loc = s->active_loc;

    if (_setjmp(ef->jb) == 0) {
        CVar ret = flcc_nil();
        if (use_interp) {
            ret = fl_interp_call_closure(s, cvar_cl(s->entry_interp_cl), 0, (const CVar *) 0);
        } else {
            FlEntryFn fn = (FlEntryFn) s->entry_fn;
            ret = fn((VarClosure *) 0);
        }
        s->err_depth--;
        g_active_state = prev;
        if (out_ret) *out_ret = ret;
        return 0;
    } else {
        s->err_depth--;
        g_active_state = prev;
        return -1;
    }
}

int flcc_call_global(FakeluaState *s, const char *name, int argc, const CVar *argv, CVar *out_ret) {
    if (!s || !name) return -1;
    CVar fn = flcc_get_global(s, name);
    if (fn.type_ == VAR_NIL) {
        snprintf(s->last_error, sizeof(s->last_error), "global function '%s' not found", name);
        return -1;
    }
    FakeluaState *prev = g_active_state;
    g_active_state = s;

    ErrorFrame *ef = &s->err_stack[s->err_depth++];
    ef->saved_lua_depth = s->lua_depth;
    ef->saved_loc = s->active_loc;

    if (_setjmp(ef->jb) == 0) {
        CVar ret = FakeluaCallClosureHost((State *) s, fn, argc, argv);
        s->err_depth--;
        g_active_state = prev;
        if (out_ret) *out_ret = ret;
        return 0;
    } else {
        s->err_depth--;
        g_active_state = prev;
        return -1;
    }
}


static char *fl_aot_read_file(const char *path, size_t *out_len) {
    void *fp = fopen(path, "rb");
    if (!fp) return (char *) 0;
    fseek(fp, 0, FL_SEEK_END);
    long sz = ftell(fp);
    if (sz < 0) { fclose(fp); return (char *) 0; }
    fseek(fp, 0, FL_SEEK_SET);
    char *buf = (char *) malloc((size_t) sz + 1);
    size_t nr = fread(buf, 1, (size_t) sz, fp);
    buf[nr] = 0;
    fclose(fp);
    if (out_len) *out_len = nr;
    return buf;
}

int flcc_compile_aot(FakeluaState *s, int file_count, const char **files, const char *out_exe) {
    if (!s || file_count <= 0 || !files || !out_exe) return -1;
    s->last_error[0] = 0;

    StrBuf protos;
    StrBuf funcs;
    protos.init_cap(4096);
    funcs.init_cap(32768);
    bool saw_pkg_main = false;

    for (int i = 0; i < file_count; ++i) {
        size_t flen = 0;
        char *code = fl_aot_read_file(files[i], &flen);
        if (!code) {
            snprintf(s->last_error, sizeof(s->last_error), "cannot open file: %s", files[i]);
            protos.destroy();
            funcs.destroy();
            return -1;
        }
        Lexer lex;
        lex.init(code, flen);
        AstPool pool;
        ast_pool_init(&pool);
        Parser parser;
        parser.init(&lex, &pool);
        AstBlock *root = parser.parse_block();
        if (parser.has_err) {
            snprintf(s->last_error, sizeof(s->last_error), "parse error (%s): %s", files[i], parser.err_msg);
            ast_pool_destroy(&pool);
            lex.destroy();
            free(code);
            protos.destroy();
            funcs.destroy();
            return -1;
        }
        CGen cg;
        cg.init();
        snprintf(cg.fn_prefix, sizeof(cg.fn_prefix), "fl_c%d", i);
        cg.generate_c_body_only(root, &protos, &funcs);
        if (cg.has_err) {
            snprintf(s->last_error, sizeof(s->last_error), "compile error (%s): %s", files[i], cg.err_msg);
            cg.destroy();
            ast_pool_destroy(&pool);
            lex.destroy();
            free(code);
            protos.destroy();
            funcs.destroy();
            return -1;
        }
        if (strcmp(cg.pkg_name, "main") == 0) saw_pkg_main = true;
        cg.destroy();
        ast_pool_destroy(&pool);
        lex.destroy();
        free(code);
    }

    StrBuf c_unit;
    c_unit.init_cap(65536);
    c_unit.append("/* Auto-generated AOT C99 unit by fakecc_port */\n");
    CGen cg_pre;
    cg_pre.init();
    cg_pre.emit_runtime_preamble(&c_unit);
    cg_pre.destroy();
    c_unit.append(
        "extern void *flcc_new_state(void);\n"
        "extern void flcc_close_state(void *s);\n"
        "extern int flcc_call_global(void *s, const char *name, int argc, const CVar *argv, CVar *out_ret);\n"
        "extern CVar flcc_get_global(void *s, const char *name);\n"
        "extern const char *flcc_last_error(void *s);\n"
        "\n"
    );
    if (protos.len > 0) c_unit.append_n(protos.data, protos.len);
    c_unit.append("\n");
    if (funcs.len > 0) c_unit.append_n(funcs.data, funcs.len);
    protos.destroy();
    funcs.destroy();

    // Emit standalone C main()
    c_unit.append("\nint main(int argc, char **argv) {\n");
    c_unit.append("    (void)argc; (void)argv;\n");
    c_unit.append("    void *s = flcc_new_state();\n");
    c_unit.append("    __fakelua_bind(s, (void *)0, (void *)0, \"aot\", (void *)0, (const void *)0, (void *)0, (int *)0, (const void *)0);\n");
    for (int i = 0; i < file_count; ++i) {
        char line[128];
        snprintf(line, sizeof(line), "    fl_c%d_chunk_main((VarClosure *)0);\n", i);
        c_unit.append(line);
    }
    if (saw_pkg_main) {
        c_unit.append(
            "    CVar init_fn = flcc_get_global(s, \"init\");\n"
            "    if (init_fn.type_ == VAR_CLOSURE) {\n"
            "        CVar r = (CVar){0};\n"
            "        if (flcc_call_global(s, \"init\", 0, (const CVar *)0, &r) != 0) {\n"
            "            fprintf(stderr, \"aot init error: %s\\n\", flcc_last_error(s));\n"
            "            flcc_close_state(s); return 1;\n"
            "        }\n"
            "        CVar fini_fn = flcc_get_global(s, \"fini\");\n"
            "        if (fini_fn.type_ == VAR_CLOSURE) {\n"
            "            CVar fr = (CVar){0};\n"
            "            flcc_call_global(s, \"fini\", 0, (const CVar *)0, &fr);\n"
            "        }\n"
            "    }\n"
        );
    }
    c_unit.append("    flcc_close_state(s);\n    return 0;\n}\n");

    char c_path[256];
    char err_path[256];
    snprintf(c_path, sizeof(c_path), "/tmp/flcc_aot_%d.c", (int) getpid());
    snprintf(err_path, sizeof(err_path), "/tmp/flcc_aot_%d.err", (int) getpid());
    void *fp = fopen(c_path, "wb");
    if (!fp) {
        snprintf(s->last_error, sizeof(s->last_error), "cannot create %s", c_path);
        c_unit.destroy();
        return -1;
    }
    fwrite(c_unit.data, 1, c_unit.len, fp);
    fclose(fp);
    c_unit.destroy();

    const char *lib_path = getenv("FLUA_LIB_PATH");
    if (!lib_path || !lib_path[0]) lib_path = (const char *) kFlLibPath_data;

    char cmd[2048];
    snprintf(cmd, sizeof(cmd),
             "gcc -O2 -rdynamic -Wno-unused-variable -Wno-unused-but-set-variable -Wno-unused-label %s %s -lm -ldl -lpthread -o %s 2>%s",
             c_path, lib_path, out_exe, err_path);
    int rc = system(cmd);
    remove(c_path);
    if (rc != 0) {
        size_t elen = 0;
        char *ebuf = fl_aot_read_file(err_path, &elen);
        snprintf(s->last_error, sizeof(s->last_error), "aot gcc link failed: %s", ebuf ? ebuf : "unknown");
        if (ebuf) free(ebuf);
        remove(err_path);
        return -1;
    }
    remove(err_path);
    return 0;
}
