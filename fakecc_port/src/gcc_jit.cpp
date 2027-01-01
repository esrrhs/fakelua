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

int flcc_compile_string(FakeluaState *s, const char *code, const char *chunk_name, bool dump_c) {
    if (!s || !code) return -1;
    if (!chunk_name) chunk_name = "<string>";
    s->last_error[0] = 0;
    s->entry_fn = (void *) 0;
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
    if (!s || !s->entry_fn) return -1;
    FakeluaState *prev = g_active_state;
    g_active_state = s;

    ErrorFrame *ef = &s->err_stack[s->err_depth++];
    ef->saved_lua_depth = s->lua_depth;
    ef->saved_loc = s->active_loc;

    if (_setjmp(ef->jb) == 0) {
        FlEntryFn fn = (FlEntryFn) s->entry_fn;
        CVar ret = fn((VarClosure *) 0);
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
