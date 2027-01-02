/* Public C embedding API & cross-backend closure isolation test for fakecc_port. */
#include "fakelua_cc.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static CVar c_mul_add(VarClosure *cl, CVar args) {
    (void)cl;
    if (flcc_argc(args) < 3) return flcc_int(0);
    int64_t a = flcc_as_int(flcc_arg(args, 0));
    int64_t b = flcc_as_int(flcc_arg(args, 1));
    int64_t c = flcc_as_int(flcc_arg(args, 2));
    return flcc_int(a * b + c);
}

static void test_backend_basic(int jit_type, const char *label) {
    FakeluaState *s = flcc_new_state();
    assert(s != NULL);
    flcc_set_jit_type(s, jit_type);
    assert(flcc_get_jit_type(s) == jit_type);

    /* 1. Register native C function and global variable */
    flcc_register_cfunc(s, "c_mul_add", c_mul_add);
    flcc_set_global(s, "HOST_TAG", flcc_string(s, "fakelua_cc", 10));

    /* 2. Compile & run Lua chunk */
    const char *src =
        "function compute(x, y)\n"
        "    return c_mul_add(x, y, 7)\n"
        "end\n"
        "function greet(name)\n"
        "    return string.format('%s:%s', HOST_TAG, string.upper(name))\n"
        "end\n"
        "function test_close_unwind()\n"
        "    local log = {}\n"
        "    local ok, err = pcall(function()\n"
        "        local a <close> = setmetatable({}, { __close = function() table.insert(log, 'a') end })\n"
        "        local b <close> = setmetatable({}, { __close = function() table.insert(log, 'b') end })\n"
        "        error('boom')\n"
        "    end)\n"
        "    assert(not ok)\n"
        "    return table.concat(log, ',')\n"
        "end\n";
    int rc = flcc_compile_string(s, src, "=embed_test", false);
    if (rc != 0) {
        fprintf(stderr, "[%s] compile failed: %s\n", label, flcc_last_error(s));
        assert(0);
    }
    CVar chunk_ret = flcc_nil();
    rc = flcc_run_chunk(s, &chunk_ret);
    assert(rc == 0);

    /* 3. Call Lua function compute(6, 7) -> 6*7+7 = 49 */
    CVar cargs[2] = { flcc_int(6), flcc_int(7) };
    CVar cret = flcc_nil();
    rc = flcc_call_global(s, "compute", 2, cargs, &cret);
    assert(rc == 0);
    assert(flcc_type(cret) == FLCC_VAR_INT);
    assert(flcc_as_int(cret) == 49);

    /* 4. Call Lua function greet("world") -> "fakelua_cc:WORLD" */
    CVar gargs[1] = { flcc_string(s, "world", 5) };
    CVar gret = flcc_nil();
    rc = flcc_call_global(s, "greet", 1, gargs, &gret);
    assert(rc == 0);
    assert(flcc_type(gret) == FLCC_VAR_STRING);
    assert(strcmp(flcc_as_cstr(gret), "fakelua_cc:WORLD") == 0);

    /* 5. Verify <close> reverse-order unwind on error (interpreter backend) */
    if (jit_type == FLCC_JIT_INTERP) {
        CVar clret = flcc_nil();
        rc = flcc_call_global(s, "test_close_unwind", 0, NULL, &clret);
        assert(rc == 0);
        assert(flcc_type(clret) == FLCC_VAR_STRING);
        assert(strcmp(flcc_as_cstr(clret), "b,a") == 0);
    }

    /* 6. Compile error reporting */
    rc = flcc_compile_string(s, "function bad( end", "=bad", false);
    assert(rc != 0);
    assert(strlen(flcc_last_error(s)) > 0);

    flcc_close_state(s);
}

static void test_cross_backend_closure_isolation(void) {
    FakeluaState *s = flcc_new_state();
    assert(s != NULL);
    flcc_register_cfunc(s, "c_mul_add", c_mul_add);

    /* Step A: Create GCC JIT closure, GCC caller, and load() closure under FLCC_JIT_GCC */
    flcc_set_jit_type(s, FLCC_JIT_GCC);
    const char *gcc_src =
        "function gcc_fn(x) return x + 10 end\n"
        "function gcc_call(f, x) return pcall(f, x) end\n"
        "function gcc_call_native(a, b, c) return c_mul_add(a, b, c) end\n"
        "loaded_from_gcc = load('local a = ...; return a + 100')\n";
    assert(flcc_compile_string(s, gcc_src, "=gcc_chunk", false) == 0);
    assert(flcc_run_chunk(s, NULL) == 0);

    /* Step B: Create Interpreter closure, Interpreter caller, and load() closure under FLCC_JIT_INTERP */
    flcc_set_jit_type(s, FLCC_JIT_INTERP);
    const char *interp_src =
        "function interp_fn(x) return x + 20 end\n"
        "function interp_call(f, x) return pcall(f, x) end\n"
        "function interp_call_native(a, b, c) return c_mul_add(a, b, c) end\n"
        "loaded_from_interp = load('local a = ...; return a + 200')\n";
    assert(flcc_compile_string(s, interp_src, "=interp_chunk", false) == 0);
    assert(flcc_run_chunk(s, NULL) == 0);

    /* 1. Under INTERP: calling gcc_fn directly MUST fail with cross-backend error */
    CVar arg1[1] = { flcc_int(5) };
    CVar out = flcc_nil();
    int rc = flcc_call_global(s, "gcc_fn", 1, arg1, &out);
    assert(rc != 0);
    assert(strstr(flcc_last_error(s), "cross-backend") != NULL);

    /* 2. Under INTERP: calling gcc_fn via Lua pcall MUST return false + cross-backend error */
    const char *chk_interp_calls_gcc =
        "local ok, err = interp_call(gcc_fn, 5)\n"
        "assert(not ok, 'expected cross-backend error')\n"
        "assert(type(err) == 'string' and string.find(err, 'cross-backend', 1, true), 'unexpected err: ' .. tostring(err))\n"
        "assert(interp_call_native(2, 3, 4) == 10)\n"
        "assert(loaded_from_gcc(7) == 107)\n"
        "assert(loaded_from_interp(7) == 207)\n";
    assert(flcc_compile_string(s, chk_interp_calls_gcc, "=chk_i2g", false) == 0);
    assert(flcc_run_chunk(s, NULL) == 0);

    /* 3. Switch to GCC: calling interp_fn directly MUST fail with cross-backend error */
    flcc_set_jit_type(s, FLCC_JIT_GCC);
    rc = flcc_call_global(s, "interp_fn", 1, arg1, &out);
    assert(rc != 0);
    assert(strstr(flcc_last_error(s), "cross-backend") != NULL);

    /* 4. Under GCC: calling interp_fn via Lua pcall MUST return false + cross-backend error;
          native C closure and load() source closures MUST succeed */
    const char *chk_gcc_calls_interp =
        "local ok, err = gcc_call(interp_fn, 5)\n"
        "assert(not ok, 'expected cross-backend error')\n"
        "assert(type(err) == 'string' and string.find(err, 'cross-backend', 1, true), 'unexpected err: ' .. tostring(err))\n"
        "assert(gcc_call_native(2, 3, 4) == 10)\n"
        "assert(loaded_from_interp(7) == 207)\n"
        "assert(loaded_from_gcc(7) == 107)\n";
    assert(flcc_compile_string(s, chk_gcc_calls_interp, "=chk_g2i", false) == 0);
    assert(flcc_run_chunk(s, NULL) == 0);

    flcc_close_state(s);
}

int main(void) {
    test_backend_basic(FLCC_JIT_GCC, "GCC_JIT");
    test_backend_basic(FLCC_JIT_INTERP, "INTERP");
    test_cross_backend_closure_isolation();
    printf("EMBED_C_API_OK (GCC_JIT + INTERP + CROSS_BACKEND_ISOLATION)\n");
    return 0;
}
