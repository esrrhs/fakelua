// CLI entry point for fakecc_port/build/flua.
package main;

static void print_usage(void) {
    printf("usage: flua [options] <script.lua> [args...]\n");
    printf("       flua -e '<code>'\n");
    printf("options:\n");
    printf("  -e <code>      execute inline Lua code\n");
    printf("  --once         run package \"main\" init() + fini() lifecycle once\n");
    printf("  --jit_type=1   accepted for C++ flua CLI compatibility (GCC JIT)\n");
    printf("  --dump-c       print generated C99 code and exit\n");
    printf("  -v, --version  print version\n");
    printf("  -h, --help     print this help\n");
}

int main(int argc, char **argv) {
    const char *script_path = (const char *) 0;
    const char *eval_code = (const char *) 0;
    bool dump_c = false;
    bool once_mode = false;

    for (int i = 1; i < argc; ++i) {
        const char *a = argv[i];
        if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            print_usage();
            return 0;
        }
        if (strcmp(a, "-v") == 0 || strcmp(a, "--version") == 0) {
            printf("flua (fakecc_port, GCC JIT backend, Lua 5.4)\n");
            return 0;
        }
        if (strcmp(a, "--dump-c") == 0) {
            dump_c = true;
            continue;
        }
        if (strcmp(a, "--once") == 0) {
            once_mode = true;
            continue;
        }
        if (strncmp(a, "--jit_type=", 11) == 0 || strncmp(a, "--log_level=", 12) == 0) {
            continue;
        }
        if (strcmp(a, "-e") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "flua: -e requires an argument\n");
                return 1;
            }
            eval_code = argv[++i];
            continue;
        }
        if (!script_path && a[0] != '-') {
            script_path = a;
            break;
        }
    }

    if (!script_path && !eval_code) {
        print_usage();
        return 1;
    }

    FakeluaState *s = flcc_new_state();
    int rc = 0;
    if (eval_code) {
        rc = flcc_compile_string(s, eval_code, "=(command line)", dump_c);
    } else {
        rc = flcc_compile_file(s, script_path, dump_c);
    }
    if (rc != 0) {
        fprintf(stderr, "flua: compile failed: %s\n", flcc_last_error(s));
        flcc_close_state(s);
        return 1;
    }
    if (dump_c) {
        flcc_close_state(s);
        return 0;
    }

    // Run top-level chunk
    CVar ret = flcc_nil();
    if (flcc_run_chunk(s, &ret) != 0) {
        fprintf(stderr, "flua: runtime error: %s\n", flcc_last_error(s));
        flcc_close_state(s);
        return 1;
    }

    // If package "main" or --once lifecycle is requested, run init -> [update] -> fini
    bool is_pkg_main = (strcmp(s->current_package, "main") == 0);
    if (once_mode || is_pkg_main) {
        CVar init_fn = flcc_get_global(s, "init");
        CVar fini_fn = flcc_get_global(s, "fini");
        CVar upd_fn = flcc_get_global(s, "update");
        if (init_fn.type_ == VAR_CLOSURE) {
            CVar init_ret = flcc_nil();
            if (flcc_call_global(s, "init", 0, (const CVar *) 0, &init_ret) != 0) {
                fprintf(stderr, "flua: init failed: %s\n", flcc_last_error(s));
                flcc_close_state(s);
                return 1;
            }
            if (!once_mode && upd_fn.type_ == VAR_CLOSURE) {
                while (1) {
                    CVar uret = flcc_nil();
                    if (flcc_call_global(s, "update", 0, (const CVar *) 0, &uret) != 0) {
                        fprintf(stderr, "flua: update failed: %s\n", flcc_last_error(s));
                        flcc_close_state(s);
                        return 1;
                    }
                    if (uret.type_ == VAR_INT && cvar_i(uret) != 0) break;
                }
            }
            if (fini_fn.type_ == VAR_CLOSURE) {
                CVar fret = flcc_nil();
                if (flcc_call_global(s, "fini", 0, (const CVar *) 0, &fret) != 0) {
                    fprintf(stderr, "flua: fini failed: %s\n", flcc_last_error(s));
                    flcc_close_state(s);
                    return 1;
                }
            }
        }
    }

    flcc_close_state(s);
    return 0;
}
