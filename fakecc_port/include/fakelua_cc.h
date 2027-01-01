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
typedef struct CVar CVar;

typedef CVar (*FakeluaCFunc)(VarClosure *cl, CVar args_multi);

/* State lifecycle */
FakeluaState *flcc_new_state(void);
void flcc_close_state(FakeluaState *s);

/* Compilation (GCC JIT backend) */
int flcc_compile_string(FakeluaState *s, const char *code, const char *chunk_name, bool dump_c);
int flcc_compile_file(FakeluaState *s, const char *path, bool dump_c);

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

/* Error inspection */
const char *flcc_last_error(FakeluaState *s);

#ifdef __cplusplus
}
#endif

#endif /* FAKELUA_CC_H */
