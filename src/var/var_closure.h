#pragma once

#include "fakelua.h"
#include <cstdint>

namespace fakelua {

// VarClosure 完整类型定义 —— 仅供 C++ 内部及 .cpp 文件使用
// fakelua.h 中仅保留 class VarClosure; 前置声明

class VarClosure {
public:
    void *func_ptr;
    int upvalue_count;
    int expected_arg_count;
    bool is_vararg;
    const char *code_str;
    CVar *upvalues[0];
};

// code_str 在 func_ptr 非空时借用低地址标记创建该闭包的引擎：
//   nullptr (0) = 原生 C++ 闭包（迭代器 / NativeMethodBridge），任意后端均可调用
//   1 = JIT_INTERP, 2 = JIT_GCC, 3 = JIT_LLVM, 4 = JIT_TCC, 5 = JIT_WASM
// 仅当 func_ptr 为空且指针值 > kMaxClosureMagicTag 时才是指向 load() 源码文本的字符串指针。
inline const char *const kInterpClosureMagic = reinterpret_cast<const char *>(static_cast<uintptr_t>(1));
inline const char *const kGccClosureMagic = reinterpret_cast<const char *>(static_cast<uintptr_t>(2));
inline const char *const kLlvmClosureMagic = reinterpret_cast<const char *>(static_cast<uintptr_t>(3));
inline const char *const kTccClosureMagic = reinterpret_cast<const char *>(static_cast<uintptr_t>(4));
inline const char *const kWasmClosureMagic = reinterpret_cast<const char *>(static_cast<uintptr_t>(5));
inline constexpr uintptr_t kMaxClosureMagicTag = 5;

inline bool IsNativeClosure(const VarClosure *cl) {
    return cl != nullptr && cl->func_ptr != nullptr && cl->code_str == nullptr;
}

// MakeIteratorClosure 构造的原生迭代器闭包在 upvalues[1] 中存有指向临时 arena
// 迭代器状态的裸指针。在 upvalues[1]->flag_ 打上该位后，PromoteConstBoxValueImpl
// 即可在写入模块级 const 上值盒时 O(1) 拦截，常规迭代与闭包调用路径零开销，
// 且不改变 VarClosure 的 C ABI 布局。
inline constexpr int kNativeIteratorStateFlagBit = 0x4;

inline bool IsNativeIteratorClosure(const VarClosure *cl) {
    return IsNativeClosure(cl) && cl->upvalue_count >= 2 && cl->upvalues[1] != nullptr &&
           (cl->upvalues[1]->flag_ & kNativeIteratorStateFlagBit) != 0;
}

inline bool IsGccClosure(const VarClosure *cl) {
    return cl != nullptr && cl->func_ptr != nullptr && cl->code_str == kGccClosureMagic;
}

inline bool IsLlvmClosure(const VarClosure *cl) {
    return cl != nullptr && cl->func_ptr != nullptr && cl->code_str == kLlvmClosureMagic;
}

inline bool IsTccClosure(const VarClosure *cl) {
    return cl != nullptr && cl->func_ptr != nullptr && cl->code_str == kTccClosureMagic;
}

inline bool IsWasmClosure(const VarClosure *cl) {
    return cl != nullptr && cl->func_ptr != nullptr && cl->code_str == kWasmClosureMagic;
}

inline bool IsSourceLoadClosure(const VarClosure *cl) {
    return cl != nullptr && cl->func_ptr == nullptr && reinterpret_cast<uintptr_t>(cl->code_str) > kMaxClosureMagicTag;
}

// 若 cl 是某个后端编译生成的 Lua 闭包，返回 true 并写出其所属后端；
// 原生 C++ 闭包（code_str == nullptr）与 load() 源码闭包返回 false。
inline bool TryGetClosureBackend(const VarClosure *cl, JITType &out) {
    if (!cl || !cl->func_ptr || cl->code_str == nullptr) {
        return false;
    }
    if (cl->code_str == kInterpClosureMagic) {
        out = JIT_INTERP;
        return true;
    }
    if (cl->code_str == kGccClosureMagic) {
        out = JIT_GCC;
        return true;
    }
    if (cl->code_str == kLlvmClosureMagic) {
        out = JIT_LLVM;
        return true;
    }
    if (cl->code_str == kTccClosureMagic) {
        out = JIT_TCC;
        return true;
    }
    if (cl->code_str == kWasmClosureMagic) {
        out = JIT_WASM;
        return true;
    }
    return false;
}

}// namespace fakelua
