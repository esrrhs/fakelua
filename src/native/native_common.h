#pragma once

#include "state/state.h"
#include "var/var_closure.h"
#include <cmath>
#include <cstdint>
#include <format>
#include <limits>
#include <string>

namespace fakelua {

// C++ 调用 Lua 闭包时传给 DispatchCall / DispatchCallClosure 的后端标记。
// 这个值不选择函数地址：闭包的机器码在 VarClosure::func_ptr 里，具名函数由调用方
// 按 VM 注册表取地址（TCC 没有再回退 GCC）。它只决定异常能否穿过代码页——
// TCC 没有展开表，必须走错误边界；GCC 多包一层边界同样安全。解释器闭包由
// IsInterpClosure 识别，与这里的标记无关，因此不会在 GCC/解释器后端静默失败。
inline constexpr JITType kNativeCallbackJit = JIT_TCC;

// Shared helpers for native library argument validation and error reporting.
// Used across native_math, native_table, native_utf8, native_string, native_io.

inline uint16_t CheckPortRange(int64_t port, const char *what, int64_t lo, int64_t hi) {
    if (port < lo || port > hi) {
        ThrowFakeluaException(std::format("{}: port {} out of range ({}-{})", what, port, lo, hi));
    }
    return static_cast<uint16_t>(port);
}

inline int CheckInt32Range(int64_t v, const char *what, const char *field, int64_t lo = 0, int64_t hi = std::numeric_limits<int>::max()) {
    if (v < lo || v > hi) {
        ThrowFakeluaException(std::format("{}: {} {} out of range", what, field, v));
    }
    return static_cast<int>(v);
}

// Throw a standardized "bad argument #N to 'fname' (expected)" exception.
[[noreturn]] inline void ThrowBadArgument(int argno, const char *fname, const char *expected) {
    std::string msg = std::string("bad argument #") + std::to_string(argno) + " to '" + fname + "' (" + expected + ")";
    ThrowFakeluaException(msg);
}

// Reject Bool/Table/Nil where a number is expected. Lua's luaL_checknumber also
// converts numeric strings, so plain String/StringId are left to the caller.
inline void CheckNumberArg(const CVar &a, int argno, const char *fname) {
    if (a.type_ == static_cast<int>(VarType::Bool) || a.type_ == static_cast<int>(VarType::Table) || a.type_ == static_cast<int>(VarType::Nil)) {
        ThrowBadArgument(argno, fname, "number expected");
    }
}

// luaL_checkinteger：Int 直接过；Float 必须能无损落成整数；数字串按同样规则转换；
// 其它类型一律 "number expected"。
// 与 Lua 5.4 对齐：float 超出 int64 范围（|d| >= 2^63）时抛
// "number has no integer representation"，而不是 UB 的 static_cast。
inline int64_t CheckIntegerArg(const CVar &a, int argno, const char *fname) {
    if (a.type_ == static_cast<int>(VarType::Int)) {
        return a.data_.i;
    }
    // int64 能表示的 double 范围是 [-2^63, 2^63)。2^63 本身无法存入 int64，
    // 直接 static_cast 是 UB，必须先拦一刀。
    static constexpr double kInt64Limit = static_cast<double>(INT64_MAX) + 1.0;// == 2^63
    if (a.type_ == static_cast<int>(VarType::Float)) {
        const double d = a.data_.f;
        if (!std::isfinite(d) || std::trunc(d) != d) {
            ThrowBadArgument(argno, fname, "number has no integer representation");
        }
        if (d < -kInt64Limit || d >= kInt64Limit) {
            ThrowBadArgument(argno, fname, "number has no integer representation");
        }
        return static_cast<int64_t>(d);
    }
    if (a.type_ == static_cast<int>(VarType::String) || a.type_ == static_cast<int>(VarType::StringId)) {
        const double d = inter::CVarToNumber(a, std::numeric_limits<double>::quiet_NaN());
        if (!std::isfinite(d)) {
            ThrowBadArgument(argno, fname, "number expected");
        }
        if (std::trunc(d) != d) {
            ThrowBadArgument(argno, fname, "number has no integer representation");
        }
        if (d < -kInt64Limit || d >= kInt64Limit) {
            ThrowBadArgument(argno, fname, "number has no integer representation");
        }
        return static_cast<int64_t>(d);
    }
    ThrowBadArgument(argno, fname, "number expected");
}

// luaL_checknumber：Int/Float 直接通过（保留 NaN/Inf）；数字串按全串匹配转换；
// 非数字字符串、Bool/Table/Nil/Closure 等一律报 "number expected"。
inline double CheckFloatArg(const CVar &a, int argno, const char *fname) {
    if (a.type_ == static_cast<int>(VarType::Float)) {
        return a.data_.f;
    }
    if (a.type_ == static_cast<int>(VarType::Int)) {
        return static_cast<double>(a.data_.i);
    }
    if (a.type_ == static_cast<int>(VarType::String) || a.type_ == static_cast<int>(VarType::StringId)) {
        std::string sv = inter::CVarToString(a, "");
        if (!sv.empty()) {
            try {
                size_t pos = 0;
                double dval = std::stod(sv, &pos);
                if (pos == sv.size()) {
                    return dval;
                }
            } catch (...) {
            }
        }
    }
    ThrowBadArgument(argno, fname, "number expected");
}

// Lua 5.4 u_posrelat: non-negative positions stay put; negative ones count from
// the end (len + pos + 1). An offset past the start returns 0. The magnitude
// check is what keeps pos == INT64_MIN from overflowing the signed addition.
inline int64_t LuaPosRelat(int64_t pos, int64_t len) {
    if (pos >= 0) {
        return pos;
    }
    const uint64_t mag = 0ull - static_cast<uint64_t>(pos);
    if (len < 0 || mag > static_cast<uint64_t>(len)) {
        return 0;
    }
    return len + pos + 1;
}

// Safe double → int64: false for NaN/Inf, non-integers, and values outside int64.
inline bool DoubleFitsInt64(double d, int64_t *out) {
    if (!std::isfinite(d) || std::trunc(d) != d) return false;
    static constexpr double kInt64Limit = static_cast<double>(INT64_MAX) + 1.0;
    if (d < -kInt64Limit || d >= kInt64Limit) return false;
    *out = static_cast<int64_t>(d);
    return true;
}

// Reject Bool/Table/Nil where a string is expected. Standard Lua 5.3: luaL_checkstring
// converts numbers to strings, so we allow Int/Float; Bool/Table/Nil are invalid.
inline void CheckStringArg(const CVar &a, int argno, const char *fname) {
    if (a.type_ == static_cast<int>(VarType::Bool) || a.type_ == static_cast<int>(VarType::Table) || a.type_ == static_cast<int>(VarType::Nil)) {
        ThrowBadArgument(argno, fname, "string expected");
    }
}

// Iterator closure construction helper.
// Standard pattern used by pairs/ipairs (basic), gmatch (string), file:lines (io):
//   - upvalue 0: State* (for allocating return values)
//   - upvalue 1: opaque iterator state pointer (type-erased)
//   - func_ptr:  the native C function implementing the iterator
// The closure is allocated from the state's non-temp arena and is valid for the
// current frame. Returns a CVar of type Closure ready to be returned to Lua.
inline CVar MakeIteratorClosure(State *state, void *func_ptr, void *iter_state) {
    auto &alloc = state->GetValueAllocator();

    // upvalue 0: State*
    auto *uv0 = static_cast<CVar *>(alloc.Alloc(sizeof(CVar)));
    uv0->type_ = static_cast<int>(VarType::Int);
    uv0->flag_ = 0;
    uv0->data_.i = reinterpret_cast<int64_t>(state);

    // upvalue 1: iterator state (type-erased pointer)
    auto *uv1 = static_cast<CVar *>(alloc.Alloc(sizeof(CVar)));
    uv1->type_ = static_cast<int>(VarType::Int);
    uv1->flag_ = kNativeIteratorStateFlagBit;
    uv1->data_.i = reinterpret_cast<int64_t>(iter_state);

    // Allocate the closure: header + 2 upvalue slots
    auto *cl = static_cast<VarClosure *>(alloc.Alloc(sizeof(VarClosure) + 2 * sizeof(CVar *)));
    cl->func_ptr = func_ptr;
    cl->upvalue_count = 2;
    cl->expected_arg_count = 2;
    cl->is_vararg = false;
    cl->code_str = nullptr;
    cl->upvalues[0] = uv0;
    cl->upvalues[1] = uv1;

    CVar res{};
    res.type_ = static_cast<int>(VarType::Closure);
    res.flag_ = 0;
    res.data_.cl = cl;
    return res;
}

// 按 Lua 调用语义（缺参补 nil、多余实参丢弃、vararg 打包为 Multi）分发具名回调，
// 优先采用登记时或当前活跃的执行后端，未编译该后端时依次回退 WASM / TCC / GCC / INTERP，支持原生函数回退。
inline CVar DispatchNamedLuaCallback(State *state, std::string_view func_name, const CVar *args, int arg_count, JITType preferred_jit) {
    if (!state || func_name.empty()) {
        return CVar{static_cast<int>(VarType::Nil)};
    }
    if (!args || arg_count < 0) {
        arg_count = 0;
    }
    if (arg_count > static_cast<int>(kMaxFunctionInputParams)) {
        ThrowFakeluaException(std::format("callback '{}' passed too many arguments ({}), max is {}", func_name, arg_count, kMaxFunctionInputParams));
    }

    if (const VmFunction *jit_func = state->GetVM().FindFunction(func_name)) {
        const bool is_vararg = jit_func->IsVararg();
        const int expected = jit_func->GetArgCount();
        JITType target_jit = preferred_jit;
        void *addr = nullptr;
        // JIT_WASM 放在 TCC/GCC/INTERP 之前：浏览器里同名函数可能同时留有 AOT 编译期的
        // INTERP 槽与后挂载的 WASM 槽，回调必须回到当前活跃的 guest 镜像；原生构建的
        // WASM 槽恒为空，多出的候选只是一次无效查找。
        const JITType candidates[7] = {preferred_jit, state->CurrentJit(), JIT_WASM, JIT_LLVM, JIT_TCC, JIT_GCC, JIT_INTERP};
        for (JITType cand: candidates) {
            if (static_cast<unsigned>(cand) < static_cast<unsigned>(JIT_MAX)) {
                if (void *p = jit_func->GetAddr(cand)) {
                    addr = p;
                    target_jit = cand;
                    break;
                }
            }
        }
        jit_func = nullptr;
        if (!addr) {
            return CVar{static_cast<int>(VarType::Nil)};
        }
        if (expected < 0 || expected > static_cast<int>(kMaxFunctionInputParams)) {
            ThrowFakeluaException(std::format("callback '{}' declares too many parameters ({}), max is {}", func_name, expected, kMaxFunctionInputParams));
        }
        if (is_vararg) {
            CVar padded[kMaxFunctionInputParams]{};
            const int fixed = (expected > 0) ? (expected - 1) : 0;
            for (int i = 0; i < fixed; ++i) {
                padded[i] = (i < arg_count) ? args[i] : inter::NativeToFakeluaNil(state);
            }
            const int extra = (arg_count > fixed) ? (arg_count - fixed) : 0;
            CVar multi = inter::AllocMultiCVar(state, extra);
            for (int i = 0; i < extra; ++i) {
                inter::SetMultiCVarElement(multi, i, args[fixed + i]);
            }
            padded[fixed] = multi;
            const int n_dispatch = (expected > 0) ? expected : 1;
            return inter::DispatchCall(state, addr, padded, n_dispatch, target_jit);
        }
        if (arg_count == expected && (expected == 0 || args != nullptr)) {
            return inter::DispatchCall(state, addr, args, expected, target_jit);
        }
        CVar padded[kMaxFunctionInputParams]{};
        for (int i = 0; i < expected; ++i) {
            padded[i] = (i < arg_count) ? args[i] : inter::NativeToFakeluaNil(state);
        }
        return inter::DispatchCall(state, addr, padded, expected, target_jit);
    }

    if (const auto *entry = state->GetVM().FindNativeFunction(func_name); entry && entry->callback) {
        CVar buf[kMaxFunctionInputParams]{};
        for (int i = 0; i < arg_count; ++i) {
            buf[i] = args[i];
        }
        return entry->callback(state, buf, arg_count);
    }
    return CVar{static_cast<int>(VarType::Nil)};
}

inline CVar DispatchNamedLuaCallback(State *state, std::string_view func_name, const CVar *args, int arg_count) {
    return DispatchNamedLuaCallback(state, func_name, args, arg_count, state ? state->CurrentJit() : JIT_TCC);
}

}// namespace fakelua
