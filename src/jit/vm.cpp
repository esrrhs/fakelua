#include "vm.h"
#include "fakelua.h"
#include "jit/jit_error_boundary.h"
#include "state/state.h"
#include "util/common.h"
#include "var/var_closure.h"
#include "var/var_multi.h"
#include "var/var_type.h"
#include <stdarg.h>

namespace fakelua {

void Vm::RegisterFunction(const VmFunction &func) {
    const auto &name = func.GetName();
    if (const auto iter = vm_functions_.find(name); iter == vm_functions_.end()) {
        vm_functions_.emplace(name, func);
    } else {
        if (owner_ && owner_->InActiveDispatch()) {
            for (int i = 0; i < JIT_MAX; ++i) {
                const auto jt = static_cast<JITType>(i);
                if (!func.GetAddr(jt)) {
                    continue;
                }
                if (auto old_handle = iter->second.GetHandle(jt); old_handle && old_handle != func.GetHandle(jt)) {
                    owner_->DeferJitHandleUnload(std::move(old_handle));
                }
            }
        }
        iter->second.Merge(func);
    }
    version_ = NextVersion();
}

void Vm::RetainHandleForCodeAddr(const void *func_ptr) {
    if (!owner_ || !func_ptr) {
        return;
    }
    for (const auto &[name, fn]: vm_functions_) {
        for (int i = 0; i < JIT_MAX; ++i) {
            const auto jt = static_cast<JITType>(i);
            if (fn.GetAddr(jt) == func_ptr) {
                if (auto h = fn.GetHandle(jt)) {
                    owner_->RetainJitHandle(std::move(h));
                }
            }
        }
    }
}

[[noreturn]] void JumpToJitErrorBoundary(State *s, std::string msg, std::string loc, std::string stack, std::string lua_stack) {
    JitErrorBoundary *boundary = s->GetJitErrorBoundary();
    boundary->msg = std::move(msg);
    boundary->loc = std::move(loc);
    boundary->stack = std::move(stack);
    boundary->lua_stack = std::move(lua_stack);
    FAKELUA_LONGJMP(boundary->buf, 1);
}

extern "C" void *FakeluaAlloc(State *state, size_t size, bool is_const) {
    return GuardJitEntry(state, [&] {
        // Native 库在 init 里仍传 is_const=false；与 JIT 的 !__fakelua_init_flag__ 对齐，强制走常量堆。
        return state->GetHeap().GetAllocator(is_const || state->InterpConstAlloc()).Alloc(size);
    });
}

extern "C" void FakeluaThrowSpec(State *state, const char *msg, const char *spec_name, const char *spec_file, int spec_line) {
    state->NoteSpecThrow(spec_name, spec_file, spec_line);
    FakeluaThrowError(state, msg);
}

extern "C" void FakeluaThrowError(State *state, const char *msg) {
    // TCC 在语句前写好栈顶帧；GCC 不在热路径写帧，按抛错提示和 C 栈一次补齐位置与调用栈。
    std::string loc;
    std::string lua_stack;
    state->CaptureLuaError(loc, lua_stack);
    state->ClearSpecThrow();
    if (InJitFrame(state)) {
        // JIT 代码直接调用本函数，中间没有需要析构的 C++ 帧，可以直接跳转
        JumpToJitErrorBoundary(state, msg, std::move(loc), CaptureStacktrace(), std::move(lua_stack));
    }
    ThrowFakeluaExceptionAt(msg, loc, lua_stack);
}

// JIT 代码（C 编译）不能直接调用 inter::AllocMultiCVar，需要 extern "C" 包装。
extern "C" __attribute__((used)) CVar FakeluaAllocMultiCVar(State *state, int count) {
    return inter::AllocMultiCVar(state, count);
}

extern "C" __attribute__((used)) void FakeluaSetMultiCVarElement(CVar *multi, int idx, CVar val) {
    inter::SetMultiCVarElement(*multi, idx, val);
}

// JIT 生成的 C 代码（TCC 是 C 编译器，用不了 C++ 的 State::JitContextScope）调用闭包
// 前后经这对接口维护"当前执行引擎"。返回旧值供 Pop 恢复，单线程无需原子操作。
extern "C" int FakeluaJitContextPush(State *s, int jit) {
    const int prev = static_cast<int>(s->CurrentJit());
    s->SetCurrentJit(static_cast<JITType>(jit));
    return prev;
}

extern "C" void FakeluaJitContextPop(State *s, int prev) {
    s->SetCurrentJit(static_cast<JITType>(prev));
}

extern "C" __attribute__((used)) void FakeluaRegisterLuaLoc(State *s, int jit_type, LuaLoc *loc) {
    if (s && loc) {
        s->RegisterLuaLoc(static_cast<JITType>(jit_type), loc);
    }
}

struct FlCallCache {
    uint64_t version;
    void *target;
    int expected_args;
    uint8_t kind;
    uint8_t is_vararg;
};

static CVar CallByNameImpl(State *state, int jit_type, std::string_view name, int arg_num, const CVar *raw_arg_arr);

extern "C" __attribute__((used)) CVar FakeluaCallByName(State *state, int jit_type, const char *name, int arg_num, ...) {
    // 参数必须在 varargs 函数自身里取出，随后的分发交给普通函数处理。
    // arg_num 超限时一个都不能读：调用方并没有真的压入这么多参数，照着读会越过实参区
    // （Windows 上直接段错误）。越限的报错留给 CallByNameImpl，它在碰 raw_arg_arr
    // 之前就会抛出。
    CVar raw_arg_arr[kMaxFunctionInputParams];
    if (LIKELY(arg_num > 0 && arg_num <= static_cast<int>(kMaxFunctionInputParams))) {
        va_list args_list;
        va_start(args_list, arg_num);
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wnon-pod-varargs"
#endif
        for (int i = 0; i < arg_num; ++i) {
            // NOLINTNEXTLINE(clang-analyzer-valist.Uninitialized)
            raw_arg_arr[i] = va_arg(args_list, CVar);
        }
#if defined(__clang__)
#pragma clang diagnostic pop
#endif
        va_end(args_list);
    }

    // 调用方可能是 JIT 代码，异常不能穿过它的帧回到 C++
    return GuardJitEntry(state, [&] { return CallByNameImpl(state, jit_type, name, arg_num, raw_arg_arr); });
}

static CVar CallNativeEntry(State *state, int jit_type, std::string_view name, const NativeFuncEntry *native_entry, int arg_num, const CVar *raw_arg_arr) {
    State::JitContextScope jit_scope(state, static_cast<JITType>(jit_type));
    const bool is_vararg = native_entry->is_vararg;
    const int expected_arg_count = native_entry->arg_count;

    if (UNLIKELY(arg_num < 0 || arg_num > static_cast<int>(kMaxFunctionInputParams))) {
        ThrowFakeluaException(std::format("FakeluaCallByName: too many arguments ({}) passed for function '{}', max is {}", arg_num, name, kMaxFunctionInputParams));
    }
    if (UNLIKELY(expected_arg_count < 0 || expected_arg_count > static_cast<int>(kMaxFunctionInputParams))) {
        ThrowFakeluaException(std::format("FakeluaCallByName: function '{}' declares too many parameters ({}), max is {}", name, expected_arg_count, kMaxFunctionInputParams));
    }

    CVar flat_args_buf[kMaxFunctionInputParams];
    int flat_count = 0;
    const bool last_is_multi = (arg_num > 0 && raw_arg_arr[arg_num - 1].type_ == static_cast<int>(VarType::Multi));
    for (int i = 0; i < arg_num; ++i) {
        if (i == arg_num - 1 && raw_arg_arr[i].type_ == static_cast<int>(VarType::Multi)) {
            VarMulti *m = raw_arg_arr[i].data_.m;
            const int extra = m ? static_cast<int>(m->GetCount()) : 0;
            if (flat_count + extra > static_cast<int>(kMaxFunctionInputParams)) {
                ThrowFakeluaException(std::format("FakeluaCallByName: too many arguments ({}), max is {}", flat_count + extra, kMaxFunctionInputParams));
            }
            if (m) {
                for (uint32_t j = 0; j < m->GetCount(); ++j) {
                    flat_args_buf[flat_count++] = m->GetVars()[j];
                }
            }
        } else if (raw_arg_arr[i].type_ == static_cast<int>(VarType::Multi)) {
            VarMulti *m = raw_arg_arr[i].data_.m;
            if (flat_count >= static_cast<int>(kMaxFunctionInputParams)) {
                ThrowFakeluaException(std::format("FakeluaCallByName: too many arguments, max is {}", kMaxFunctionInputParams));
            }
            flat_args_buf[flat_count++] = (m && m->GetCount() > 0) ? m->GetVars()[0] : (CVar) {static_cast<int>(VarType::Nil)};
        } else {
            if (flat_count >= static_cast<int>(kMaxFunctionInputParams)) {
                ThrowFakeluaException(std::format("FakeluaCallByName: too many arguments, max is {}", kMaxFunctionInputParams));
            }
            flat_args_buf[flat_count++] = raw_arg_arr[i];
        }
    }

    if (UNLIKELY(!is_vararg && !last_is_multi && flat_count != expected_arg_count)) {
        ThrowFakeluaException(std::format("FakeluaCallByName: function '{}' expects {} argument(s), got {}", name, expected_arg_count, flat_count));
    }
    return native_entry->callback(state, flat_args_buf, flat_count);
}

static CVar CallByNameImpl(State *state, int jit_type, std::string_view name, int arg_num, const CVar *raw_arg_arr) {
    // 查找函数：优先 JIT，其次 C++ 原生。FindFunction 避免每次拷贝 VmFunction。
    const VmFunction *jit_func = state->GetVM().FindFunction(name);
    if (!jit_func) {
        const NativeFuncEntry *native_entry = state->GetVM().FindNativeFunction(name);
        if (UNLIKELY(!native_entry)) {
            ThrowFakeluaException(std::format("FakeluaCallByName: function '{}' not found", name));
        }
        return CallNativeEntry(state, jit_type, name, native_entry, arg_num, raw_arg_arr);
    }

    // 记录"当前 Lua 调用方引擎"：native 函数内登记的异步回调据此派回同一引擎。
    // 作用域覆盖整个函数（含嵌套的 Lua 回调），退出时恢复外层引擎。
    State::JitContextScope jit_scope(state, static_cast<JITType>(jit_type));

    // 确定 is_vararg / expected_arg_count / fixed_arg_count，并提前取出 addr，
    // 避免调用期间 RegisterFunction 触发 rehash 后仍持有 jit_func 指针。
    const bool is_vararg = jit_func->IsVararg();
    const int expected_arg_count = jit_func->GetArgCount();
    const int fixed_arg_count = is_vararg ? std::max(0, expected_arg_count - 1) : expected_arg_count;
    void *const jit_addr = jit_func->GetAddr(static_cast<JITType>(jit_type));
    jit_func = nullptr;

    if (UNLIKELY(arg_num > static_cast<int>(kMaxFunctionInputParams))) {
        ThrowFakeluaException(std::format("FakeluaCallByName: too many arguments ({}) passed for function '{}', max is {}", arg_num, name, kMaxFunctionInputParams));
    }

    // 形参个数也要限：下面按 expected_arg_count 往 temp_arg_arr（定长 32）里写，
    // 声明了超过上限的形参会越界（FlCallClosure 里同样有这层保护）。
    if (UNLIKELY(expected_arg_count < 0 || expected_arg_count > static_cast<int>(kMaxFunctionInputParams))) {
        ThrowFakeluaException(std::format("FakeluaCallByName: function '{}' declares too many parameters ({}), max is {}", name, expected_arg_count, kMaxFunctionInputParams));
    }

    // 展开 Multi / 补齐参数
    const CVar *arg_arr = nullptr;
    const bool last_is_multi = (arg_num > 0 && raw_arg_arr[arg_num - 1].type_ == static_cast<int>(VarType::Multi));
    CVar temp_arg_arr[kMaxFunctionInputParams];

    if (LIKELY(!is_vararg && arg_num == expected_arg_count && !last_is_multi)) {
        arg_arr = raw_arg_arr;
    } else {
        // 展开 Multi 参数到 flat_args
        CVar flat_args_buf[kMaxFunctionInputParams];
        int flat_count = 0;
        for (int i = 0; i < arg_num; ++i) {
            if (i == arg_num - 1 && raw_arg_arr[i].type_ == static_cast<int>(VarType::Multi)) {
                VarMulti *m = raw_arg_arr[i].data_.m;
                const int extra = m ? static_cast<int>(m->GetCount()) : 0;
                if (flat_count + extra > static_cast<int>(kMaxFunctionInputParams)) {
                    ThrowFakeluaException(std::format("FakeluaCallByName: too many arguments ({}), max is {}", flat_count + extra, kMaxFunctionInputParams));
                }
                if (m) {
                    for (uint32_t j = 0; j < m->GetCount(); ++j) {
                        flat_args_buf[flat_count++] = m->GetVars()[j];
                    }
                }
            } else if (raw_arg_arr[i].type_ == static_cast<int>(VarType::Multi)) {
                VarMulti *m = raw_arg_arr[i].data_.m;
                if (flat_count >= static_cast<int>(kMaxFunctionInputParams)) {
                    ThrowFakeluaException(std::format("FakeluaCallByName: too many arguments, max is {}", kMaxFunctionInputParams));
                }
                flat_args_buf[flat_count++] = (m && m->GetCount() > 0) ? m->GetVars()[0] : (CVar) {static_cast<int>(VarType::Nil)};
            } else {
                if (flat_count >= static_cast<int>(kMaxFunctionInputParams)) {
                    ThrowFakeluaException(std::format("FakeluaCallByName: too many arguments, max is {}", kMaxFunctionInputParams));
                }
                flat_args_buf[flat_count++] = raw_arg_arr[i];
            }
        }

        if (UNLIKELY(is_vararg)) {
            for (int i = 0; i < fixed_arg_count; ++i) {
                temp_arg_arr[i] = i < flat_count ? flat_args_buf[i] : (CVar) {static_cast<int>(VarType::Nil)};
            }
            const int vararg_count = std::max(0, flat_count - fixed_arg_count);
            VarMulti *m = VarMulti::AllocTemp(state, vararg_count);
            for (int i = 0; i < vararg_count; ++i) {
                m->GetVars()[i] = flat_args_buf[fixed_arg_count + i];
            }
            CVar vararg_cvar;
            vararg_cvar.type_ = static_cast<int>(VarType::Multi);
            vararg_cvar.flag_ = 0;
            vararg_cvar.data_.m = m;
            temp_arg_arr[fixed_arg_count] = vararg_cvar;
        } else {
            if (UNLIKELY(!last_is_multi && flat_count != expected_arg_count)) {
                ThrowFakeluaException(std::format("FakeluaCallByName: function '{}' expects {} argument(s), got {}", name, expected_arg_count, flat_count));
            }
            for (int i = 0; i < expected_arg_count; ++i) {
                temp_arg_arr[i] = i < flat_count ? flat_args_buf[i] : (CVar) {static_cast<int>(VarType::Nil)};
            }
        }
        arg_arr = temp_arg_arr;
    }

    // 分发：JIT 编译的 lua 函数
    if (UNLIKELY(!jit_addr)) {
        ThrowFakeluaException(std::format("FakeluaCallByName: function '{}' has no address for jit_type {}", name, jit_type));
    }

    // 走 DispatchCall 而不是在这里再展开一遍调用阶梯：它自带 JIT 错误边界，
    // 被调用方出错时本函数的帧才能正常析构。
    return inter::DispatchCall(state, jit_addr, arg_arr, expected_arg_count, static_cast<JITType>(jit_type));
}

CVar CallByNameArgs(State *state, int jit_type, std::string_view name, int arg_num, const CVar *args) {
    return GuardJitEntry(state, [&] { return CallByNameImpl(state, jit_type, name, arg_num, args); });
}

extern "C" __attribute__((used)) CVar FakeluaCallNativeCached(State *state, const void *native_entry_ptr, int arg_num, CVar *args) {
    return GuardJitEntry(state, [&] {
        const auto *entry = static_cast<const NativeFuncEntry *>(native_entry_ptr);
        return entry->callback(state, args, arg_num);
    });
}

extern "C" __attribute__((used)) CVar FakeluaCallByNameCached(State *state, int jit_type, const char *name, FlCallCache *cache, int arg_num, ...) {
    CVar raw_arg_arr[kMaxFunctionInputParams];
    if (LIKELY(arg_num > 0 && arg_num <= static_cast<int>(kMaxFunctionInputParams))) {
        va_list args_list;
        va_start(args_list, arg_num);
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wnon-pod-varargs"
#endif
        for (int i = 0; i < arg_num; ++i) {
            // NOLINTNEXTLINE(clang-analyzer-valist.Uninitialized)
            raw_arg_arr[i] = va_arg(args_list, CVar);
        }
#if defined(__clang__)
#pragma clang diagnostic pop
#endif
        va_end(args_list);
    }

    return GuardJitEntry(state, [&] {
        if (cache && (jit_type == JIT_GCC || jit_type == JIT_TCC || jit_type == JIT_WASM || jit_type == JIT_LLVM) && name) {
            const auto &vm = state->GetVM();
            const uint64_t vm_ver = *vm.VersionPtr();
            const std::string_view sv(name);
            if (cache->version == vm_ver && cache->kind == 2 && cache->target != nullptr) {
                return CallNativeEntry(state, jit_type, sv, static_cast<const NativeFuncEntry *>(cache->target), arg_num, raw_arg_arr);
            }
            if (cache->version != vm_ver) {
                if (const VmFunction *jf = vm.FindFunction(sv)) {
                    if (void *addr = jf->GetAddr(static_cast<JITType>(jit_type))) {
                        cache->target = addr;
                        cache->expected_args = jf->GetArgCount();
                        cache->is_vararg = jf->IsVararg() ? 1 : 0;
                        cache->kind = 1;
                        cache->version = vm_ver;
                    } else {
                        cache->version = 0;
                    }
                } else if (const NativeFuncEntry *ne = vm.FindNativeFunction(sv)) {
                    cache->target = const_cast<NativeFuncEntry *>(ne);
                    cache->expected_args = ne->arg_count;
                    cache->is_vararg = ne->is_vararg ? 1 : 0;
                    cache->kind = 2;
                    cache->version = vm_ver;
                    return CallNativeEntry(state, jit_type, sv, ne, arg_num, raw_arg_arr);
                } else {
                    cache->version = 0;
                }
            }
        }
        return CallByNameImpl(state, jit_type, name, arg_num, raw_arg_arr);
    });
}

}// namespace fakelua
