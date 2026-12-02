#include "jit/tcc_handle.h"
#include "interp/interpreter.h"
#include "jit/vm.h"
#include "state/state.h"
#include "util/logging.h"
#include <libtcc.h>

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

TCCHandle::TCCHandle(State *s, const CompileConfig &cfg) : s_(s) {
    const auto &config = s->GetStateConfig();
    tcc_state_ = tcc_new();
    if (!tcc_state_) {
        ThrowFakeluaException("tcc_new() failed to create TCC state");
    }
    if (!cfg.debug_mode) {
        tcc_set_options(tcc_state_, "-O2");
    }
    for (const auto &path: config.tcc_config.include_paths) {
        tcc_add_sysinclude_path(tcc_state_, path.c_str());
    }
    for (const auto &path: config.tcc_config.library_paths) {
        tcc_add_library_path(tcc_state_, path.c_str());
    }
    for (const auto &path: config.tcc_config.libraries) {
        tcc_add_library(tcc_state_, path.c_str());
    }

    tcc_set_output_type(tcc_state_, TCC_OUTPUT_MEMORY);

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
