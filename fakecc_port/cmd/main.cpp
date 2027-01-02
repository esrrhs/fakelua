// CLI entry point for fakecc_port/build/flua.
package main;

static void print_usage(void) {
    printf("usage: flua [options] <script.lua | dir/>...\n");
    printf("       flua -e '<code>'\n");
    printf("options:\n");
    printf("  -e <code>         execute inline Lua code\n");
    printf("  --once            run package \"main\" init() + fini() lifecycle once\n");
    printf("  --aot_out=<exe>   AOT compile scripts into a standalone executable\n");
    printf("  --jit_type=n      1=GCC JIT (default), 2=Interpreter (matches C++ flua)\n");
    printf("  --dump-c          print generated C99 code and exit\n");
    printf("  -v, --version     print version\n");
    printf("  -h, --help        print this help\n");
}

static bool ends_with_lua(const char *s) {
    size_t n = strlen(s);
    return n > 4 && strcmp(s + n - 4, ".lua") == 0;
}

static void collect_lua_files(const char *path, char ***list, int *cnt, int *cap) {
    void *dir = opendir(path);
    if (!dir) {
        // Regular file
        if (*cnt >= *cap) {
            int ncap = *cap == 0 ? 16 : (*cap) * 2;
            *list = (char **) realloc(*list, (size_t) ncap * sizeof(char *));
            *cap = ncap;
        }
        size_t len = strlen(path);
        char *copy = (char *) malloc(len + 1);
        memcpy(copy, path, len + 1);
        (*list)[(*cnt)++] = copy;
        return;
    }
    int start = *cnt;
    while (1) {
        fl_dirent *ent = (fl_dirent *) readdir(dir);
        if (!ent) break;
        if (ent->d_name[0] == '.') continue;
        if (!ends_with_lua(ent->d_name)) continue;
        size_t plen = strlen(path);
        size_t nlen = strlen(ent->d_name);
        char *full = (char *) malloc(plen + nlen + 2);
        memcpy(full, path, plen);
        size_t off = plen;
        if (off > 0 && full[off - 1] != '/') full[off++] = '/';
        memcpy(full + off, ent->d_name, nlen + 1);
        if (*cnt >= *cap) {
            int ncap = *cap == 0 ? 16 : (*cap) * 2;
            *list = (char **) realloc(*list, (size_t) ncap * sizeof(char *));
            *cap = ncap;
        }
        (*list)[(*cnt)++] = full;
    }
    closedir(dir);
    // Sort newly added files lexicographically
    for (int i = start; i < *cnt; ++i) {
        for (int j = i + 1; j < *cnt; ++j) {
            if (strcmp((*list)[j], (*list)[i]) < 0) {
                char *tmp = (*list)[i];
                (*list)[i] = (*list)[j];
                (*list)[j] = tmp;
            }
        }
    }
}

int main(int argc, char **argv) {
    char **inputs = (char **) 0;
    int input_cnt = 0;
    int input_cap = 0;
    const char *eval_code = (const char *) 0;
    const char *aot_out = (const char *) 0;
    bool dump_c = false;
    bool once_mode = false;
    int jit_type = 1;

    for (int i = 1; i < argc; ++i) {
        const char *a = argv[i];
        if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            print_usage();
            return 0;
        }
        if (strcmp(a, "-v") == 0 || strcmp(a, "--version") == 0) {
            printf("flua (fakecc_port, GCC JIT + Interpreter backends, Lua 5.4)\n");
            return 0;
        }
        if (strcmp(a, "--dump-c") == 0) { dump_c = true; continue; }
        if (strcmp(a, "--once") == 0) { once_mode = true; continue; }
        if (strncmp(a, "--jit_type=", 11) == 0) {
            jit_type = (int) strtoll(a + 11, (char **) 0, 10);
            if (jit_type != 1 && jit_type != 2) {
                fprintf(stderr, "flua: invalid or unavailable --jit_type=%d (supported: 1=GCC JIT, 2=Interpreter)\n", jit_type);
                return 1;
            }
            continue;
        }
        if (strncmp(a, "--log_level=", 12) == 0) continue;
        if (strncmp(a, "--aot_out=", 10) == 0) { aot_out = a + 10; continue; }
        if (strcmp(a, "--aot_out") == 0 && i + 1 < argc) { aot_out = argv[++i]; continue; }
        if (strcmp(a, "-e") == 0) {
            if (i + 1 >= argc) { fprintf(stderr, "flua: -e requires an argument\n"); return 1; }
            eval_code = argv[++i];
            continue;
        }
        if (a[0] != '-') {
            collect_lua_files(a, &inputs, &input_cnt, &input_cap);
        }
    }

    if (input_cnt == 0 && !eval_code) {
        print_usage();
        return 1;
    }

    if (aot_out) {
        FakeluaState *s = flcc_new_state();
        int rc = flcc_compile_aot(s, input_cnt, (const char **) inputs, aot_out);
        if (rc != 0) {
            fprintf(stderr, "flua: AOT compile failed: %s\n", flcc_last_error(s));
            flcc_close_state(s);
            for (int i = 0; i < input_cnt; ++i) free(inputs[i]);
            if (inputs) free(inputs);
            return 1;
        }
        flcc_close_state(s);
        for (int i = 0; i < input_cnt; ++i) free(inputs[i]);
        if (inputs) free(inputs);
        return 0;
    }

    FakeluaState *s = flcc_new_state();
    flcc_set_jit_type(s, jit_type);
    bool saw_pkg_main = false;

    if (eval_code) {
        if (flcc_compile_string(s, eval_code, "=(command line)", dump_c) != 0) {
            fprintf(stderr, "flua: compile failed: %s\n", flcc_last_error(s));
            flcc_close_state(s);
            return 1;
        }
        if (!dump_c) {
            if (strcmp(s->current_package, "main") == 0) saw_pkg_main = true;
            CVar ret = flcc_nil();
            if (flcc_run_chunk(s, &ret) != 0) {
                fprintf(stderr, "flua: runtime error: %s\n", flcc_last_error(s));
                flcc_close_state(s);
                return 1;
            }
        }
    } else {
        for (int i = 0; i < input_cnt; ++i) {
            if (flcc_compile_file(s, inputs[i], dump_c) != 0) {
                fprintf(stderr, "flua: compile failed: %s\n", flcc_last_error(s));
                flcc_close_state(s);
                return 1;
            }
            if (!dump_c) {
                if (strcmp(s->current_package, "main") == 0) saw_pkg_main = true;
                CVar ret = flcc_nil();
                if (flcc_run_chunk(s, &ret) != 0) {
                    fprintf(stderr, "flua: runtime error: %s\n", flcc_last_error(s));
                    flcc_close_state(s);
                    return 1;
                }
            }
        }
    }

    for (int i = 0; i < input_cnt; ++i) free(inputs[i]);
    if (inputs) free(inputs);

    if (dump_c) {
        flcc_close_state(s);
        return 0;
    }

    if (once_mode || saw_pkg_main) {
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
