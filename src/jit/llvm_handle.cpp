#include "jit/llvm_handle.h"
#include "interp/interpreter.h"
#include "jit/vm.h"
#include "state/state.h"
#include "util/exception.h"
#include "util/logging.h"

#include <llvm/ExecutionEngine/Orc/Core.h>
#include <llvm/ExecutionEngine/Orc/ExecutionUtils.h>
#include <llvm/ExecutionEngine/Orc/JITTargetMachineBuilder.h>
#include <llvm/ExecutionEngine/Orc/LLJIT.h>
#include <llvm/Support/CodeGen.h>
#include <llvm/ExecutionEngine/Orc/Shared/ExecutorAddress.h>
#include <llvm/ExecutionEngine/Orc/Shared/ExecutorSymbolDef.h>
#include <llvm/Support/Error.h>
#include <llvm/Support/TargetSelect.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <format>
#include <mutex>

namespace fakelua {

struct CVar;
struct VarTable;

extern "C" void FakeluaLogLua(State *s, int level, CVar msg, const char *file, int line, const char *fname);
extern "C" int GetLogLevel(State *s);
extern "C" void FlEnsureNativeSpecSnapshot(VarTable *t);
extern "C" void FakeluaRegisterLuaLoc(State *s, int jit_type, LuaLoc *loc);
extern "C" void FakeluaRegisterFnMap(State *s, const void *owner, const FlLuaFnMap *map, int count, const char *file);
extern "C" void FlHostStringLower(char *dst, const char *src, int len);
extern "C" void FlHostStringUpper(char *dst, const char *src, int len);
extern "C" void FlHostStringReverse(char *dst, const char *src, int len);

namespace {

void EnsureLlvmTargetInitialized() {
    static std::once_flag flag;
    std::call_once(flag, []() {
        llvm::InitializeNativeTarget();
        llvm::InitializeNativeTargetAsmPrinter();
        llvm::InitializeNativeTargetAsmParser();
    });
}

void *HostMemchr(const void *s, int c, size_t n) {
    return std::memchr(const_cast<void *>(s), c, n);
}

void RegisterLlvmRuntimeSymbols(llvm::orc::LLJIT &jit) {
    llvm::orc::SymbolMap syms;
    auto add_sym = [&](const char *name, void *addr) {
        if (addr) {
            syms[jit.mangleAndIntern(name)] = llvm::orc::ExecutorSymbolDef(
                    llvm::orc::ExecutorAddr::fromPtr(addr),
                    llvm::JITSymbolFlags::Exported);
        }
    };
    auto add_fn = [&](const char *name, auto *fn) {
        add_sym(name, reinterpret_cast<void *>(fn));
    };

    // libc / libm symbols matching c_tcc_freestanding.h
    add_fn("memcpy", memcpy);
    add_fn("memmove", memmove);
    add_fn("memset", memset);
    add_fn("memcmp", memcmp);
    add_fn("memchr", HostMemchr);
    add_fn("strlen", strlen);
    add_fn("strcmp", strcmp);
    add_fn("strncmp", strncmp);

    add_fn("snprintf", snprintf);
    add_fn("sprintf", sprintf);

    add_fn("abort", ::abort);
    add_fn("malloc", ::malloc);
    add_fn("calloc", ::calloc);
    add_fn("realloc", ::realloc);
    add_fn("free", ::free);
    add_fn("abs", static_cast<int (*)(int)>(::abs));
    add_fn("labs", static_cast<long (*)(long)>(::labs));
    add_fn("llabs", static_cast<long long (*)(long long)>(::llabs));
    add_fn("rand", ::rand);
    add_fn("srand", ::srand);

    add_fn("time", ::time);
    add_fn("clock", ::clock);

    add_fn("floor", static_cast<double (*)(double)>(floor));
    add_fn("ceil", static_cast<double (*)(double)>(ceil));
    add_fn("fabs", static_cast<double (*)(double)>(fabs));
    add_fn("fmod", static_cast<double (*)(double, double)>(fmod));
    add_fn("pow", static_cast<double (*)(double, double)>(pow));
    add_fn("sqrt", static_cast<double (*)(double)>(sqrt));
    add_fn("sin", static_cast<double (*)(double)>(sin));
    add_fn("cos", static_cast<double (*)(double)>(cos));
    add_fn("tan", static_cast<double (*)(double)>(tan));
    add_fn("sinh", static_cast<double (*)(double)>(sinh));
    add_fn("cosh", static_cast<double (*)(double)>(cosh));
    add_fn("tanh", static_cast<double (*)(double)>(tanh));
    add_fn("asin", static_cast<double (*)(double)>(asin));
    add_fn("acos", static_cast<double (*)(double)>(acos));
    add_fn("atan", static_cast<double (*)(double)>(atan));
    add_fn("atan2", static_cast<double (*)(double, double)>(atan2));
    add_fn("exp", static_cast<double (*)(double)>(exp));
    add_fn("log", static_cast<double (*)(double)>(log));
    add_fn("log2", static_cast<double (*)(double)>(log2));
    add_fn("log10", static_cast<double (*)(double)>(log10));
    add_fn("modf", static_cast<double (*)(double, double *)>(modf));
    add_fn("ldexp", static_cast<double (*)(double, int)>(ldexp));
    add_fn("frexp", static_cast<double (*)(double, int *)>(frexp));
    add_fn("trunc", static_cast<double (*)(double)>(trunc));
    add_fn("round", static_cast<double (*)(double)>(round));

    // fakelua host runtime symbols
    add_fn("FakeluaAlloc", FakeluaAlloc);
    add_fn("FakeluaThrowError", FakeluaThrowError);
    add_fn("FakeluaThrowSpec", FakeluaThrowSpec);
    add_fn("FakeluaCallByName", FakeluaCallByName);
    add_fn("FakeluaCallByNameCached", FakeluaCallByNameCached);
    add_fn("FakeluaCallNativeCached", FakeluaCallNativeCached);
    add_fn("FlEvalLoadClosure", FlEvalLoadClosure);
    add_fn("FakeluaInterpCall", FakeluaInterpCall);
    add_fn("FakeluaAllocMultiCVar", FakeluaAllocMultiCVar);
    add_fn("FakeluaSetMultiCVarElement", FakeluaSetMultiCVarElement);
    add_fn("FakeluaJitContextPush", FakeluaJitContextPush);
    add_fn("FakeluaJitContextPop", FakeluaJitContextPop);
    add_fn("FakeluaLogLua", FakeluaLogLua);
    add_fn("GetLogLevel", GetLogLevel);
    add_fn("FlEnsureNativeSpecSnapshot", FlEnsureNativeSpecSnapshot);
    add_fn("FakeluaRegisterLuaLoc", FakeluaRegisterLuaLoc);
    add_fn("FakeluaRegisterFnMap", FakeluaRegisterFnMap);
    add_fn("FakeluaPromoteConstBoxValue", FakeluaPromoteConstBoxValue);
    add_fn("FlHostStringLower", FlHostStringLower);
    add_fn("FlHostStringUpper", FlHostStringUpper);
    add_fn("FlHostStringReverse", FlHostStringReverse);

    auto &jd = jit.getMainJITDylib();
    if (auto err = jd.define(llvm::orc::absoluteSymbols(std::move(syms)))) {
        std::string msg = llvm::toString(std::move(err));
        ThrowFakeluaException(std::format("LLVM JIT failed to register runtime symbols: {}", msg));
    }

    // Fallback to current process symbols for compiler-rt / libgcc / libc helpers.
    auto gen = llvm::orc::DynamicLibrarySearchGenerator::GetForCurrentProcess(jit.getDataLayout().getGlobalPrefix());
    if (!gen) {
        std::string msg = llvm::toString(gen.takeError());
        ThrowFakeluaException(std::format("LLVM JIT failed to attach process symbol generator: {}", msg));
    }
    jd.addGenerator(std::move(*gen));
}

}// namespace

LlvmHandle::LlvmHandle(State *s, const CompileConfig &cfg) : s_(s) {
    EnsureLlvmTargetInitialized();

    auto jtmb_or_err = llvm::orc::JITTargetMachineBuilder::detectHost();
    if (!jtmb_or_err) {
        std::string msg = llvm::toString(jtmb_or_err.takeError());
        ThrowFakeluaException(std::format("LLVM JIT failed to detect host target: {}", msg));
    }
    jtmb_or_err->setCodeGenOptLevel(cfg.debug_mode ? llvm::CodeGenOptLevel::None : llvm::CodeGenOptLevel::Aggressive);

    auto jit_or_err = llvm::orc::LLJITBuilder().setJITTargetMachineBuilder(std::move(*jtmb_or_err)).create();
    if (!jit_or_err) {
        std::string msg = llvm::toString(jit_or_err.takeError());
        ThrowFakeluaException(std::format("LLVM JIT failed to create LLJIT: {}", msg));
    }
    jit_ = std::move(*jit_or_err);
    RegisterLlvmRuntimeSymbols(*jit_);
}

LlvmHandle::~LlvmHandle() {
    if (s_ && lua_loc_) {
        s_->UnregisterLuaLoc(JIT_LLVM, lua_loc_);
        lua_loc_ = nullptr;
    }
    jit_.reset();
}

void *LlvmHandle::LookupSymbol(const std::string &name) const {
    if (!jit_) {
        return nullptr;
    }
    auto sym = jit_->lookup(name);
    if (!sym) {
        llvm::consumeError(sym.takeError());
        return nullptr;
    }
    return sym->toPtr<void *>();
}

}// namespace fakelua

#ifdef FAKELUA_LLVM_POLLY_STUB
#include <llvm/Passes/PassPlugin.h>
// Debian/Ubuntu libclangCodeGen.a references getPollyPluginInfo() via LLVM's
// Extension.def even when optional libpolly-*-dev is not installed. JIT_LLVM
// never enables Polly passes, so a no-op registration satisfies static linking.
::llvm::PassPluginLibraryInfo getPollyPluginInfo() {
    return {LLVM_PLUGIN_API_VERSION, "Polly", "0.0", [](llvm::PassBuilder &) {}};
}
#endif
