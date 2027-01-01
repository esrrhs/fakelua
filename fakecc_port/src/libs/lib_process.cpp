// process module: process.run(argv_table, opts?) -> stdout, stderr, exit_code
package main;

static void fl_proc_read_file(const char *path, StrBuf *out) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return;
    char buf[4096];
    while (true) {
        size_t n = fread(buf, 1, sizeof(buf), fp);
        if (n == 0) break;
        out->append_n(buf, n);
        if (out->len > 8 * 1024 * 1024) break;
    }
    fclose(fp);
}

static CVar fl_process_run(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    CVar a0 = flcc_arg(args, 0);
    if (a0.type_ != VAR_TABLE || !cvar_t(a0)) FakeluaThrowError((State *) s, "bad argument #1 to 'process.run' (argv table expected)");
    int64_t argc = fl_table_rawlen(cvar_t(a0));
    if (argc < 1) FakeluaThrowError((State *) s, "process.run: argv must be a non-empty table");
    char **argv = (char **) calloc((size_t) argc + 1, sizeof(char *));
    for (int64_t i = 0; i < argc; ++i) {
        CVar v = fl_table_rawget(cvar_t(a0), flcc_int(i + 1));
        int l = 0;
        const char *cs = fl_cvar_str_ptr(s, v, &l);
        argv[i] = (char *) malloc((size_t) l + 1);
        memcpy(argv[i], cs, (size_t) l);
        argv[i][l] = 0;
    }

    const char *stdin_data = "";
    int stdin_len = 0;
    const char *cwd = (const char *) 0;
    int64_t timeout_ms = 0;
    CVar env_tbl = flcc_nil();
    if (flcc_argc(args) >= 2 && flcc_arg(args, 1).type_ != VAR_NIL) {
        CVar opts = flcc_arg(args, 1);
        if (opts.type_ != VAR_TABLE || !cvar_t(opts)) {
            FakeluaThrowError((State *) s, "bad argument #2 to 'process.run' (table expected)");
        }
        CVar v_in = fl_table_get_cstr(s, opts, "stdin");
        if (v_in.type_ != VAR_NIL) {
            if (v_in.type_ != VAR_STRING) FakeluaThrowError((State *) s, "process.run: opts.stdin must be string");
            stdin_data = fl_cvar_str_ptr(s, v_in, &stdin_len);
        }
        CVar v_cwd = fl_table_get_cstr(s, opts, "cwd");
        if (v_cwd.type_ != VAR_NIL) {
            if (v_cwd.type_ != VAR_STRING) FakeluaThrowError((State *) s, "process.run: opts.cwd must be string");
            cwd = fl_cvar_str_ptr(s, v_cwd, (int *) 0);
        }
        CVar v_to = fl_table_get_cstr(s, opts, "timeout_ms");
        if (v_to.type_ != VAR_NIL) {
            if (v_to.type_ != VAR_INT && v_to.type_ != VAR_FLOAT) FakeluaThrowError((State *) s, "process.run: opts.timeout_ms must be number");
            timeout_ms = flcc_as_int(v_to);
        }
        env_tbl = fl_table_get_cstr(s, opts, "env");
        if (env_tbl.type_ != VAR_NIL) {
            if (env_tbl.type_ != VAR_TABLE || !cvar_t(env_tbl)) {
                FakeluaThrowError((State *) s, "process.run: opts.env must be table");
            }
            int en = 0;
            FlKV *ekvs = fl_collect_kvs(cvar_t(env_tbl), &en);
            for (int i = 0; i < en; ++i) {
                if (ekvs[i].key.type_ != VAR_STRING || ekvs[i].val.type_ != VAR_STRING) {
                    free(ekvs);
                    FakeluaThrowError((State *) s, "process.run: opts.env entries must be string->string");
                }
            }
            free(ekvs);
        }
    }

    char in_path[64];
    char out_path[64];
    char err_path[64];
    strcpy(in_path, "/tmp/flproc_in_XXXXXX");
    strcpy(out_path, "/tmp/flproc_out_XXXXXX");
    strcpy(err_path, "/tmp/flproc_err_XXXXXX");
    int fd_in = mkstemp(in_path);
    int fd_out = mkstemp(out_path);
    int fd_err = mkstemp(err_path);
    if (fd_in >= 0 && stdin_len > 0) {
        write(fd_in, stdin_data, (size_t) stdin_len);
    }
    if (fd_in >= 0) close(fd_in);
    if (fd_out >= 0) close(fd_out);
    if (fd_err >= 0) close(fd_err);

    pid_t pid = fork();
    if (pid == 0) {
        if (cwd && cwd[0]) { if (chdir(cwd) != 0) _exit(127); }
        if (env_tbl.type_ == VAR_TABLE && cvar_t(env_tbl)) {
            int en = 0;
            FlKV *ekvs = fl_collect_kvs(cvar_t(env_tbl), &en);
            for (int i = 0; i < en; ++i) {
                const char *ek = fl_cvar_str_ptr(s, ekvs[i].key, (int *) 0);
                const char *ev = fl_cvar_str_ptr(s, ekvs[i].val, (int *) 0);
                setenv(ek, ev, 1);
            }
            free(ekvs);
        }
        int rfd = open(in_path, 0); // O_RDONLY
        int wfd = open(out_path, 1 | 64 | 512, 0600); // O_WRONLY|O_CREAT|O_TRUNC
        int efd = open(err_path, 1 | 64 | 512, 0600);
        if (rfd >= 0) { dup2(rfd, 0); close(rfd); }
        if (wfd >= 0) { dup2(wfd, 1); close(wfd); }
        if (efd >= 0) { dup2(efd, 2); close(efd); }
        execvp(argv[0], argv);
        _exit(127);
    }

    int exit_code = -1;
    if (pid > 0) {
        int status = 0;
        if (timeout_ms <= 0) {
            waitpid(pid, &status, 0);
            if ((status & 0x7f) == 0) exit_code = (status >> 8) & 0xff;
            else exit_code = 128 + (status & 0x7f);
        } else {
            int64_t deadline = fl_now_ms() + timeout_ms;
            while (true) {
                pid_t r = waitpid(pid, &status, 1); // WNOHANG
                if (r == pid) {
                    if ((status & 0x7f) == 0) exit_code = (status >> 8) & 0xff;
                    else exit_code = 128 + (status & 0x7f);
                    break;
                }
                if (fl_now_ms() >= deadline) {
                    kill(pid, 9);
                    waitpid(pid, &status, 0);
                    exit_code = 9;
                    break;
                }
                usleep(5000);
            }
        }
    }

    StrBuf out_sb;
    StrBuf err_sb;
    out_sb.init();
    err_sb.init();
    fl_proc_read_file(out_path, &out_sb);
    fl_proc_read_file(err_path, &err_sb);
    unlink(in_path);
    unlink(out_path);
    unlink(err_path);
    for (int64_t i = 0; i < argc; ++i) free(argv[i]);
    free(argv);

    CVar res = fl_make_multi3(s, flcc_string(s, out_sb.data, (int) out_sb.len), flcc_string(s, err_sb.data, (int) err_sb.len), flcc_int(exit_code));
    out_sb.destroy();
    err_sb.destroy();
    return res;
}

void fl_register_lib_process(FakeluaState *s) {
    CVar t = fl_table_new(s);
    fl_table_set_fn(s, t, "run", fl_process_run);
    flcc_set_global(s, "process", t);
}
