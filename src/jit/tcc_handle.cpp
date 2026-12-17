#include "jit/tcc_handle.h"
#include "interp/interpreter.h"
#include "jit/vm.h"
#include "state/state.h"
#include "util/logging.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <libtcc.h>

#if !defined(_WIN32)
#include <dlfcn.h>
#endif

namespace fakelua {

// 前向声明 CVar（完整定义在 fakelua.h）
struct CVar;

// 声明日志函数（定义在 util/logging.cpp）
extern "C" void FakeluaLogLua(State *s, int level, CVar msg, const char *file, int line, const char *fname);
extern "C" int GetLogLevel(State *s);
struct VarTable;
extern "C" void FlEnsureNativeSpecSnapshot(VarTable *t);
extern "C" void FakeluaRegisterLuaLoc(State *s, int jit_type, LuaLoc *loc);
extern "C" void FakeluaRegisterFnMap(State *s, const void *owner, const FlLuaFnMap *map, int count, const char *file);
extern "C" void FlHostStringLower(char *dst, const char *src, int len);
extern "C" void FlHostStringUpper(char *dst, const char *src, int len);
extern "C" void FlHostStringReverse(char *dst, const char *src, int len);

#if defined(__x86_64__) && !defined(_WIN32)
extern "C" void *__va_arg(void *ap, int arg_type, int size, int align);
#endif
extern "C" int fakelua_tcc_builtin_clzll(unsigned long long x);
extern "C" int fakelua_tcc_builtin_clzl(unsigned long x);
extern "C" int fakelua_tcc_builtin_clz(unsigned int x);
#if defined(_WIN32) && (defined(__x86_64__) || defined(_M_X64))
// Defined by TinyCC win32/lib/chkstk.S, compiled and archived into libtcc.a by
// tinycc_external (see src/CMakeLists.txt). MinGW x64 has no leading underscore.
extern "C" void __chkstk(void);
#endif

namespace {

void AddSym(TCCState *s, const char *name, void *addr) {
    if (addr) {
        tcc_add_symbol(s, name, addr);
    }
}

template<typename T>
void AddFn(TCCState *s, const char *name, T *fn) {
    AddSym(s, name, reinterpret_cast<void *>(fn));
}

void *HostMemchr(const void *s, int c, size_t n) {
    return std::memchr(const_cast<void *>(s), c, n);
}

void *HostDlSym(const char *name) {
#if defined(_WIN32)
    (void)name;
    return nullptr;
#else
    return dlsym(RTLD_DEFAULT, name);
#endif
}

// Bind the C/libm symbols the freestanding TCC TU may reference, plus common
// libgcc/tcc1 helpers that codegen can emit for int<->float conversions.
void RegisterTccRuntimeSymbols(TCCState *s) {
    AddFn(s, "memcpy", memcpy);
    AddFn(s, "memmove", memmove);
    AddFn(s, "memset", memset);
    AddFn(s, "memcmp", memcmp);
    AddFn(s, "memchr", HostMemchr);
    AddFn(s, "strlen", strlen);
    AddFn(s, "strcmp", strcmp);
    AddFn(s, "strncmp", strncmp);

    AddFn(s, "snprintf", snprintf);
    AddFn(s, "sprintf", sprintf);

    AddFn(s, "abort", ::abort);
    AddFn(s, "malloc", ::malloc);
    AddFn(s, "calloc", ::calloc);
    AddFn(s, "realloc", ::realloc);
    AddFn(s, "free", ::free);
    AddFn(s, "abs", static_cast<int (*)(int)>(::abs));
    AddFn(s, "labs", static_cast<long (*)(long)>(::labs));
    AddFn(s, "llabs", static_cast<long long (*)(long long)>(::llabs));
    AddFn(s, "rand", ::rand);
    AddFn(s, "srand", ::srand);

    AddFn(s, "time", ::time);
    AddFn(s, "clock", ::clock);

    AddFn(s, "floor", static_cast<double (*)(double)>(floor));
    AddFn(s, "ceil", static_cast<double (*)(double)>(ceil));
    AddFn(s, "fabs", static_cast<double (*)(double)>(fabs));
    AddFn(s, "fmod", static_cast<double (*)(double, double)>(fmod));
    AddFn(s, "pow", static_cast<double (*)(double, double)>(pow));
    AddFn(s, "sqrt", static_cast<double (*)(double)>(sqrt));
    AddFn(s, "sin", static_cast<double (*)(double)>(sin));
    AddFn(s, "cos", static_cast<double (*)(double)>(cos));
    AddFn(s, "tan", static_cast<double (*)(double)>(tan));
    AddFn(s, "sinh", static_cast<double (*)(double)>(sinh));
    AddFn(s, "cosh", static_cast<double (*)(double)>(cosh));
    AddFn(s, "tanh", static_cast<double (*)(double)>(tanh));
    AddFn(s, "asin", static_cast<double (*)(double)>(asin));
    AddFn(s, "acos", static_cast<double (*)(double)>(acos));
    AddFn(s, "atan", static_cast<double (*)(double)>(atan));
    AddFn(s, "atan2", static_cast<double (*)(double, double)>(atan2));
    AddFn(s, "exp", static_cast<double (*)(double)>(exp));
    AddFn(s, "log", static_cast<double (*)(double)>(log));
    AddFn(s, "log2", static_cast<double (*)(double)>(log2));
    AddFn(s, "log10", static_cast<double (*)(double)>(log10));
    AddFn(s, "modf", static_cast<double (*)(double, double *)>(modf));
    AddFn(s, "ldexp", static_cast<double (*)(double, int)>(ldexp));
    AddFn(s, "frexp", static_cast<double (*)(double, int *)>(frexp));
    AddFn(s, "trunc", static_cast<double (*)(double)>(trunc));
    AddFn(s, "round", static_cast<double (*)(double)>(round));

#if defined(__x86_64__) && !defined(_WIN32)
    AddFn(s, "__va_arg", __va_arg);
#endif
    AddFn(s, "__builtin_clzll", fakelua_tcc_builtin_clzll);
    AddFn(s, "__builtin_clzl", fakelua_tcc_builtin_clzl);
    AddFn(s, "__builtin_clz", fakelua_tcc_builtin_clz);
#if defined(_WIN32) && (defined(__x86_64__) || defined(_M_X64))
    // Taking the address also keeps the asm symbol alive under --gc-sections.
    AddFn(s, "__chkstk", __chkstk);
#endif

    // libgcc / libtcc1 helpers commonly emitted for 64-bit float conversions.
    static const char *kHelpers[] = {
            "__divdi3",
            "__udivdi3",
            "__moddi3",
            "__umoddi3",
            "__floatdidf",
            "__floatdisf",
            "__fixdfdi",
            "__fixunsdfdi",
            "__fixsfdi",
            "__fixunssfdi",
            "__floatundidf",
            "__floatundisf",
            "__fixxfdi",
            "__fixunsxfdi",
            "__floatundixf",
            nullptr,
    };
    for (const char **p = kHelpers; *p; ++p) {
        AddSym(s, *p, HostDlSym(*p));
    }
}

}// namespace

TCCHandle::TCCHandle(State *s, const CompileConfig &cfg) : s_(s) {
    const auto &config = s->GetStateConfig();
    tcc_state_ = tcc_new();
    if (!tcc_state_) {
        ThrowFakeluaException("tcc_new() failed to create TCC state");
    }

    // Portable single-exe TCC JIT: never search CONFIG_TCCDIR (build-tree path
    // baked into libtcc.a) or the host /usr/include. Generated code under
    // __TINYC__ uses freestanding decls; runtime symbols are bound below.
    tcc_set_options(tcc_state_, "-nostdinc");
    tcc_set_options(tcc_state_, "-nostdlib");
    if (!cfg.debug_mode) {
        tcc_set_options(tcc_state_, "-O2");
    }

    // Must come after -nostdinc so default {B}/include:/usr/include are skipped.
    tcc_set_output_type(tcc_state_, TCC_OUTPUT_MEMORY);

    for (const auto &path: config.tcc_config.include_paths) {
        tcc_add_sysinclude_path(tcc_state_, path.c_str());
    }
    for (const auto &path: config.tcc_config.library_paths) {
        tcc_add_library_path(tcc_state_, path.c_str());
    }
    for (const auto &path: config.tcc_config.libraries) {
        tcc_add_library(tcc_state_, path.c_str());
    }

    RegisterTccRuntimeSymbols(tcc_state_);

    // 添加 JIT 代码可能调用的符号
    tcc_add_symbol(tcc_state_, "FakeluaAlloc", reinterpret_cast<void *>(FakeluaAlloc));
    tcc_add_symbol(tcc_state_, "FakeluaThrowError", reinterpret_cast<void *>(FakeluaThrowError));
    tcc_add_symbol(tcc_state_, "FakeluaThrowSpec", reinterpret_cast<void *>(FakeluaThrowSpec));
    tcc_add_symbol(tcc_state_, "FakeluaCallByName", reinterpret_cast<void *>(FakeluaCallByName));
    tcc_add_symbol(tcc_state_, "FakeluaCallByNameCached", reinterpret_cast<void *>(FakeluaCallByNameCached));
    tcc_add_symbol(tcc_state_, "FakeluaCallNativeCached", reinterpret_cast<void *>(FakeluaCallNativeCached));
    tcc_add_symbol(tcc_state_, "FlEvalLoadClosure", reinterpret_cast<void *>(FlEvalLoadClosure));
    tcc_add_symbol(tcc_state_, "FakeluaInterpCall", reinterpret_cast<void *>(FakeluaInterpCall));
    tcc_add_symbol(tcc_state_, "FakeluaAllocMultiCVar", reinterpret_cast<void *>(FakeluaAllocMultiCVar));
    tcc_add_symbol(tcc_state_, "FakeluaSetMultiCVarElement", reinterpret_cast<void *>(FakeluaSetMultiCVarElement));
    tcc_add_symbol(tcc_state_, "FakeluaJitContextPush", reinterpret_cast<void *>(FakeluaJitContextPush));
    tcc_add_symbol(tcc_state_, "FakeluaJitContextPop", reinterpret_cast<void *>(FakeluaJitContextPop));
    tcc_add_symbol(tcc_state_, "FakeluaLogLua", reinterpret_cast<void *>(FakeluaLogLua));
    tcc_add_symbol(tcc_state_, "GetLogLevel", reinterpret_cast<void *>(GetLogLevel));
    tcc_add_symbol(tcc_state_, "FlEnsureNativeSpecSnapshot", reinterpret_cast<void *>(FlEnsureNativeSpecSnapshot));
    tcc_add_symbol(tcc_state_, "FakeluaRegisterLuaLoc", reinterpret_cast<void *>(FakeluaRegisterLuaLoc));
    tcc_add_symbol(tcc_state_, "FakeluaRegisterFnMap", reinterpret_cast<void *>(FakeluaRegisterFnMap));
    tcc_add_symbol(tcc_state_, "FakeluaPromoteConstBoxValue", reinterpret_cast<void *>(FakeluaPromoteConstBoxValue));
    tcc_add_symbol(tcc_state_, "FlHostStringLower", reinterpret_cast<void *>(FlHostStringLower));
    tcc_add_symbol(tcc_state_, "FlHostStringUpper", reinterpret_cast<void *>(FlHostStringUpper));
    tcc_add_symbol(tcc_state_, "FlHostStringReverse", reinterpret_cast<void *>(FlHostStringReverse));
    tcc_define_symbol(tcc_state_, "FAKELUA_JIT_TYPE", std::to_string(static_cast<int>(JIT_TCC)).c_str());
}

TCCHandle::~TCCHandle() {
    if (s_ && lua_loc_) {
        s_->UnregisterLuaLoc(JIT_TCC, lua_loc_);
        lua_loc_ = nullptr;
    }
    if (tcc_state_) {
        tcc_delete(tcc_state_);
        tcc_state_ = nullptr;
    }
}

}// namespace fakelua
