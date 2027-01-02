/* Public C embedding API test for fakecc_port (include/fakelua_cc.h + libfakelua_cc.a). */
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

int main(void) {
    FakeluaState *s = flcc_new_state();
    assert(s != NULL);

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
        "end\n";
    int rc = flcc_compile_string(s, src, "=embed_test", false);
    if (rc != 0) {
        fprintf(stderr, "compile failed: %s\n", flcc_last_error(s));
        return 1;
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

    /* 5. Compile error reporting */
    rc = flcc_compile_string(s, "function bad( end", "=bad", false);
    assert(rc != 0);
    assert(strlen(flcc_last_error(s)) > 0);

    flcc_close_state(s);
    printf("EMBED_C_API_OK (compute=%lld greet=%s)\n",
           (long long) flcc_as_int(cret), "fakelua_cc:WORLD");
    return 0;
}
