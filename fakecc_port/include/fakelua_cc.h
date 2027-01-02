/*
 * Public C / FakeCC embedding API for fakecc_port (fakelua).
 * Mirrors include/fakelua.h capabilities with a clean C ABI.
 */
#ifndef FAKELUA_CC_H
#define FAKELUA_CC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct FakeluaState FakeluaState;
typedef struct VarClosure VarClosure;

/* 16-byte SysV x86_64 INTEGER-class value representation (matches C runtime ABI). */
typedef struct CVar {
    int type_;
    int flag_;
    int64_t raw_;
} CVar;

enum {
    FLCC_VAR_NIL     = 0,
    FLCC_VAR_BOOL    = 1,
    FLCC_VAR_INT     = 2,
    FLCC_VAR_FLOAT   = 3,
    FLCC_VAR_STRING  = 4,
    FLCC_VAR_TABLE   = 5,
    FLCC_VAR_CLOSURE = 6,
    FLCC_VAR_MULTI   = 7
};

/* Native C function signature (called from Lua via FakeluaCallClosureHost / JIT). */
typedef CVar (*FakeluaCFunc)(VarClosure *cl, CVar args_multi);

/* State lifecycle */
FakeluaState *flcc_new_state(void);
void flcc_close_state(FakeluaState *s);

/* Execution backend selection (matches C++ fakelua JITType numbering) */
#define FLCC_JIT_GCC    1
#define FLCC_JIT_INTERP 2

void flcc_set_jit_type(FakeluaState *s, int jit_type);
int  flcc_get_jit_type(FakeluaState *s);

/* Compilation (dispatches to active backend: GCC JIT or Interpreter) */
int flcc_compile_string(FakeluaState *s, const char *code, const char *chunk_name, bool dump_c);
int flcc_compile_file(FakeluaState *s, const char *path, bool dump_c);
int flcc_compile_aot(FakeluaState *s, int file_count, const char **files, const char *out_exe);

/* Execution */
int flcc_call_global(FakeluaState *s, const char *name, int argc, const CVar *argv, CVar *out_ret);
int flcc_run_chunk(FakeluaState *s, CVar *out_ret);

/* Global / builtin registration */
void flcc_register_cfunc(FakeluaState *s, const char *name, FakeluaCFunc fn);
void flcc_set_global(FakeluaState *s, const char *name, CVar val);
CVar flcc_get_global(FakeluaState *s, const char *name);

/* Value constructors */
CVar flcc_nil(void);
CVar flcc_bool(bool b);
CVar flcc_int(int64_t v);
CVar flcc_float(double v);
CVar flcc_string(FakeluaState *s, const char *str, int len);

/* Value extractors */
int flcc_type(CVar v);
bool flcc_as_bool(CVar v);
int64_t flcc_as_int(CVar v);
double flcc_as_float(CVar v);
const char *flcc_as_cstr(CVar v);
int flcc_argc(CVar args_multi);
CVar flcc_arg(CVar args_multi, int idx);

/* Error inspection */
const char *flcc_last_error(FakeluaState *s);

#ifdef __cplusplus
}
#endif

#endif /* FAKELUA_CC_H */
