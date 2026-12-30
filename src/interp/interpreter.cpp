#include "interp/interpreter.h"
#include "interp/func_proto.h"
#include "interp/runtime.h"
#include "jit/jit_error_boundary.h"
#include "jit/vm.h"
#include "native/table/native_table.h"
#include "state/const_string.h"
#include "state/state.h"
#include "util/exception.h"
#include "util/macro.h"
#include "var/var.h"
#include "var/var_closure.h"
#include "var/var_multi.h"
#include "var/var_string.h"
#include "var/var_table.h"
#include <algorithm>
#include <format>
#include <string_view>
#include <vector>

namespace fakelua {

namespace {

std::string_view ConstToName(const CVar &c) {
    if (c.type_ == static_cast<int>(VarType::StringId)) {
        return ConstString::GetString(c.data_.i);
    }
    if (c.type_ == static_cast<int>(VarType::String) && c.data_.s) {
        return c.data_.s->Str();
    }
    return {};
}

struct NamedCallTarget {
    FuncProto *proto = nullptr;
    const NativeFuncEntry *native = nullptr;
    bool direct = false;
    bool native_direct = false;
};

#if defined(__GNUC__)
__attribute__((noinline))
#endif
void RefillNamedCallCache(State *s, FuncProto *caller, const Inst &inst, InterpCallCache &slot, uint64_t ver) {
    const std::string_view name = ConstToName(caller->constants[static_cast<size_t>(inst.sbx)]);
    FuncProto *found_proto = nullptr;
    const NativeFuncEntry *found_native = nullptr;
    if ((inst.c & kCallLocalUnit) != 0 && caller->unit != nullptr) {
        if (const auto it = caller->unit->local_funcs.find(name); it != caller->unit->local_funcs.end() && it->second) {
            found_proto = it->second;
        }
    }
    if (found_proto == nullptr) {
        if (const VmFunction *fn = s->GetVM().FindFunction(name)) {
            if (void *addr = fn->GetAddr(JIT_INTERP)) {
                found_proto = AsInterpProto(addr);
            }
        } else {
            found_native = s->GetVM().FindNativeFunction(name);
        }
    }
    slot.proto = found_proto;
    slot.native = found_native;
    slot.vm_version = ver;
}

// 文件级命名调用的调用点缓存。命中且实参个数精确、非变参、末参不是 Multi 时 direct 为真；
// 目标是原生函数且无 Multi 实参、满足定参/变参要求时 native_direct 为真，直接调回调不再查哈希表。
NamedCallTarget ResolveNamedCall(State *s, FuncProto *caller, const Inst *ip_after, const Inst &inst, int nargs, const CVar *args) {
    NamedCallTarget out;
    if (caller == nullptr || ip_after == nullptr || caller->code.empty() || caller->call_cache.empty()) {
        return out;
    }
    const ptrdiff_t off = ip_after - caller->code.data() - 1;
    if (off < 0 || static_cast<size_t>(off) >= caller->call_cache.size()) {
        return out;
    }
    InterpCallCache &slot = caller->call_cache[static_cast<size_t>(off)];
    const uint64_t ver = *s->GetVM().VersionPtr();
    if (FL_VM_UNLIKELY(slot.vm_version != ver)) {
        RefillNamedCallCache(s, caller, inst, slot, ver);
    }
    out.proto = slot.proto;
    out.native = slot.native;
    if (out.proto != nullptr) {
        const bool last_multi = nargs > 0 && args != nullptr && args[nargs - 1].type_ == static_cast<int>(VarType::Multi);
        out.direct = !out.proto->is_vararg && !last_multi && nargs == out.proto->param_count && nargs <= static_cast<int>(kMaxFunctionInputParams);
    } else if (out.native != nullptr) {
        bool has_multi = false;
        for (int i = 0; i < nargs; ++i) {
            if (FL_VM_UNLIKELY(args[i].type_ == static_cast<int>(VarType::Multi))) {
                has_multi = true;
                break;
            }
        }
        out.native_direct = !has_multi && (out.native->is_vararg || nargs == out.native->arg_count);
    }
    return out;
}

CVar LookupGlobal(FuncProto *proto, std::string_view name) {
    if (name == "_VERSION") {
        CVar v{};
        v.type_ = static_cast<int>(VarType::StringId);
        v.data_.i = proto->unit->state->GetConstString().Alloc(std::string("Fakelua ") + FAKELUA_VERSION_STRING);
        return v;
    }
    const auto it = proto->unit->globals.find(name);
    if (it == proto->unit->globals.end()) {
        return interp_rt::Nil();
    }
    return it->second;
}

void SetGlobal(FuncProto *proto, std::string_view name, CVar v) {
    // init 内 NewTable 已带 CONST_FLAG，只禁止 SETTABLE 改内容。
    // 重绑定（g = {x=1}）对齐 CGen 对 static CVar 的直接赋值，必须放行（编译期已拒绝用户再赋）。
    auto &g = proto->unit->globals;
    if (auto it = g.find(name); it != g.end()) {
        it->second = v;
        return;
    }
    g.emplace(std::string(name), v);
}

// 出错指令的行号：取值时 ip 已自增，异常抛出点对应的就是刚取出的那条指令。
int InterpInstLine(FuncProto *proto, const Inst *ip) {
    if (proto == nullptr || ip == nullptr || proto->code.empty() || proto->lineinfo.empty()) {
        return 0;
    }
    const auto offset = ip - proto->code.data();
    if (offset <= 0 || static_cast<size_t>(offset) > proto->lineinfo.size()) {
        return 0;
    }
    return proto->lineinfo[static_cast<size_t>(offset) - 1];
}

// 调用指令执行前记下主叫方所在行，被调函数抛错时调用栈上这一帧还指着调用点。
void NoteInterpCallLine(State *s, FuncProto *proto, const Inst *ip) {
    s->SetTopLuaLine(InterpInstLine(proto, ip));
}

// 只在这一层补位置，内层帧已经补过的不再覆盖，于是位置总是最内层那条 Lua 指令。
// 同时把行号写进栈顶帧，再把整条 Lua 调用栈拷进异常。
void AnnotateInterpLocation(State *s, FuncProto *proto, const Inst *ip, FakeluaException &e) {
    const int line = InterpInstLine(proto, ip);
    if (line > 0) {
        s->SetTopLuaLine(line);
    }
    if (!e.HasLoc() && line > 0 && proto != nullptr && proto->unit != nullptr) {
        e.SetLoc(std::format("{}:{}", proto->unit->file_name, line));
    }
    e.SetLuaStack(s->FormatLuaStack());
}

struct InterpLuaStackFrame {
    State *s;
    LuaFrame saved_overflow{};
    explicit InterpLuaStackFrame(State *state, FuncProto *proto) : s(state) {
        const char *file = (proto != nullptr && proto->unit != nullptr) ? proto->unit->file_name.c_str() : nullptr;
        const char *name = (proto != nullptr) ? proto->name.c_str() : nullptr;
        s->PushLuaFrame(name, file, 0, &saved_overflow);
    }
    ~InterpLuaStackFrame() {
        s->PopLuaFrame(&saved_overflow);
    }
    InterpLuaStackFrame(const InterpLuaStackFrame &) = delete;
    InterpLuaStackFrame &operator=(const InterpLuaStackFrame &) = delete;
};

// 解释器帧内再调解释器：当前引擎通常已是 INTERP，错误位置走 lineinfo，
// 不必再套 DispatchCall 的 JitContextScope / LuaLocScope。若从尚未切换引擎
// 的入口进来（例如 init），先把 CurrentJit 设成 INTERP 再执行。
CVar InterpExecuteInContext(State *s, FuncProto *proto, const CVar *args, int arg_count, VarClosure *cl) {
    if (s->CurrentJit() != JIT_INTERP) {
        State::JitContextScope jit_scope(s, JIT_INTERP);
        return InterpreterExecute(s, proto, args, arg_count, cl);
    }
    return InterpreterExecute(s, proto, args, arg_count, cl);
}

inline CVar InterpCallNativeDirect(State *s, const NativeFuncEntry *native, CVar *args, int nargs) {
    if (FL_VM_UNLIKELY(s->CurrentJit() != JIT_INTERP)) {
        State::JitContextScope jit_scope(s, JIT_INTERP);
        return native->callback(s, args, nargs);
    }
    return native->callback(s, args, nargs);
}

int FlattenByNameArgs(const CVar *raw, int arg_num, CVar *flat);

#if defined(__GNUC__)
__attribute__((noinline))
#endif
CVar InterpCallNativeSlow(State *s, const NativeFuncEntry *native, std::string_view name, const CVar *raw, int nargs) {
    if (UNLIKELY(native->arg_count < 0 || native->arg_count > static_cast<int>(kMaxFunctionInputParams))) {
        ThrowFakeluaException(std::format("FakeluaCallByName: function '{}' declares too many parameters ({}), max is {}", name, native->arg_count, kMaxFunctionInputParams));
    }
    CVar flat[kMaxFunctionInputParams];
    const int nflat = FlattenByNameArgs(raw, nargs, flat);
    const bool last_is_multi = (nargs > 0 && raw[nargs - 1].type_ == static_cast<int>(VarType::Multi));
    if (UNLIKELY(!native->is_vararg && !last_is_multi && nflat != native->arg_count)) {
        ThrowFakeluaException(std::format("FakeluaCallByName: function '{}' expects {} argument(s), got {}", name, native->arg_count, nflat));
    }
    return InterpCallNativeDirect(s, native, nflat == 0 ? nullptr : flat, nflat);
}

[[noreturn]]
#if defined(__GNUC__)
__attribute__((noinline, cold))
#endif
void InterpThrowIndexError(bool non_table) {
    if (non_table) {
        ThrowFakeluaException("attempt to index a non-table value");
    }
    ThrowFakeluaException("table index is nil");
}

#if defined(__GNUC__)
__attribute__((noinline))
#endif
CVar InterpGetTableSlow(State *s, CVar t, CVar k) {
    if (UNLIKELY(t.type_ != interp_rt::kTable)) {
        InterpThrowIndexError(true);
    }
    if (UNLIKELY(k.type_ == interp_rt::kNil)) {
        InterpThrowIndexError(false);
    }
    if (k.type_ == interp_rt::kInt) {
        return table::TableHelper::GetTableInt(s, t, k.data_.i);
    }
    return table::TableHelper::GetTable(s, t, k);
}

#if defined(__GNUC__)
__attribute__((noinline))
#endif
void InterpSetTableSlow(State *s, CVar t, CVar k, CVar v) {
    if (UNLIKELY(t.type_ != interp_rt::kTable)) {
        InterpThrowIndexError(true);
    }
    if (UNLIKELY(k.type_ == interp_rt::kNil)) {
        InterpThrowIndexError(false);
    }
    table::TableHelper::SetTable(s, t, k, v);
}

template<bool HasBoxes>
inline CVar InterpMakeMulti(State *s, CVar *stk, CVar **boxp, int base, int n) {
    if constexpr (!HasBoxes) {
        return interp_rt::MakeMulti(s, stk + base, static_cast<uint32_t>(n));
    } else {
        if (FL_VM_LIKELY(n <= static_cast<int>(kMaxFunctionInputParams))) {
            CVar vals[kMaxFunctionInputParams];
            for (int i = 0; i < n; ++i) {
                vals[i] = interp_rt::VmSlot<HasBoxes>(stk, boxp, base + i);
            }
            return interp_rt::MakeMulti(s, vals, static_cast<uint32_t>(n));
        }
        std::vector<CVar> vals(static_cast<size_t>(n));
        for (int i = 0; i < n; ++i) {
            vals[static_cast<size_t>(i)] = interp_rt::VmSlot<HasBoxes>(stk, boxp, base + i);
        }
        return interp_rt::MakeMulti(s, vals.data(), static_cast<uint32_t>(n));
    }
}

template<bool HasBoxes>
inline CVar InterpCombineMulti(State *s, CVar *stk, CVar **boxp, int base, int nprefix) {
    const CVar last = interp_rt::VmSlot<HasBoxes>(stk, boxp, base + nprefix);
    if constexpr (!HasBoxes) {
        return interp_rt::CombineMulti(s, stk + base, static_cast<uint32_t>(nprefix), last);
    } else {
        if (FL_VM_LIKELY(nprefix <= static_cast<int>(kMaxFunctionInputParams))) {
            CVar prefix[kMaxFunctionInputParams];
            for (int i = 0; i < nprefix; ++i) {
                prefix[i] = interp_rt::VmSlot<HasBoxes>(stk, boxp, base + i);
            }
            return interp_rt::CombineMulti(s, prefix, static_cast<uint32_t>(nprefix), last);
        }
        std::vector<CVar> prefix(static_cast<size_t>(nprefix));
        for (int i = 0; i < nprefix; ++i) {
            prefix[static_cast<size_t>(i)] = interp_rt::VmSlot<HasBoxes>(stk, boxp, base + i);
        }
        return interp_rt::CombineMulti(s, prefix.data(), static_cast<uint32_t>(nprefix), last);
    }
}

// 文件级 / 全局命名调用的快路径：签名匹配且目标是 INTERP 原型时直接 InterpreterExecute，
// 跳过 CallByName 的 VmFunction 拷贝、GuardJitEntry 与参数再装箱。
// 变参、末参 Multi、参数个数不一致、原生函数或无 INTERP 地址时返回 false，由调用方走 CallByNameArgs。
bool TryInterpNamedCall(State *s, std::string_view name, const CVar *args, int nargs, CVar &ret) {
    const VmFunction *fn = s->GetVM().FindFunction(name);
    if (!fn) {
        return false;
    }
    void *addr = fn->GetAddr(JIT_INTERP);
    if (!addr || fn->IsVararg()) {
        return false;
    }
    const int expected = fn->GetArgCount();
    const bool last_is_multi = (nargs > 0 && args[nargs - 1].type_ == static_cast<int>(VarType::Multi));
    if (last_is_multi || nargs != expected) {
        return false;
    }
    ret = InterpExecuteInContext(s, AsInterpProto(addr), args, nargs, nullptr);
    return true;
}

void RequestTailTrampoline(State *s, FuncProto *new_proto, VarClosure *new_cl, const CVar *args, int arg_count) {
    auto &tail = s->GetInterpState().tail;
    tail.pending = true;
    tail.proto = new_proto;
    tail.cl = new_cl;
    tail.arg_count = arg_count;
    for (int i = 0; i < arg_count; ++i) {
        tail.args[i] = args[i];
    }
}

int FlattenByNameArgs(const CVar *raw, int arg_num, CVar *flat) {
    int flat_count = 0;
    for (int i = 0; i < arg_num; ++i) {
        if (i == arg_num - 1 && raw[i].type_ == static_cast<int>(VarType::Multi)) {
            VarMulti *m = raw[i].data_.m;
            const int extra = m ? static_cast<int>(m->GetCount()) : 0;
            if (flat_count + extra > static_cast<int>(kMaxFunctionInputParams)) {
                ThrowFakeluaException(std::format("interpreter: too many arguments ({}), max is {}", flat_count + extra, kMaxFunctionInputParams));
            }
            if (m) {
                for (uint32_t j = 0; j < m->GetCount(); ++j) {
                    flat[flat_count++] = m->GetVars()[j];
                }
            }
        } else if (raw[i].type_ == static_cast<int>(VarType::Multi)) {
            VarMulti *m = raw[i].data_.m;
            if (flat_count >= static_cast<int>(kMaxFunctionInputParams)) {
                ThrowFakeluaException(std::format("interpreter: too many arguments, max is {}", kMaxFunctionInputParams));
            }
            flat[flat_count++] = (m && m->GetCount() > 0) ? m->GetVars()[0] : interp_rt::Nil();
        } else {
            if (flat_count >= static_cast<int>(kMaxFunctionInputParams)) {
                ThrowFakeluaException(std::format("interpreter: too many arguments, max is {}", kMaxFunctionInputParams));
            }
            flat[flat_count++] = raw[i];
        }
    }
    return flat_count;
}

// 按闭包签名装箱（与 DispatchCallClosure 一致）：变参打进最后的 Multi，缺参补 nil，多余丢掉。
int PackClosureCallArgs(State *s, VarClosure *cl, const CVar *flat, int flat_count, CVar *packed) {
    const int expected = cl->expected_arg_count;
    if (expected < 0 || expected > static_cast<int>(kMaxFunctionInputParams)) {
        ThrowFakeluaException("too many arguments");
    }
    if (cl->is_vararg) {
        const int fixed = (expected > 0) ? (expected - 1) : 0;
        for (int i = 0; i < fixed; ++i) {
            packed[i] = (i < flat_count) ? flat[i] : interp_rt::Nil();
        }
        const int extra = (flat_count > fixed) ? (flat_count - fixed) : 0;
        CVar multi = inter::AllocMultiCVar(s, extra);
        for (int i = 0; i < extra; ++i) {
            inter::SetMultiCVarElement(multi, i, flat[fixed + i]);
        }
        packed[fixed] = multi;
        return (expected > 0) ? expected : 1;
    }
    for (int i = 0; i < expected; ++i) {
        packed[i] = (i < flat_count) ? flat[i] : interp_rt::Nil();
    }
    return expected;
}

// 按 CallByName 规则装箱：非变参且末参不是 Multi 时实参个数必须精确匹配。
int PackNamedCallArgs(State *s, std::string_view name, bool is_vararg, int expected, const CVar *raw, int raw_n, const CVar *flat, int flat_count, CVar *packed) {
    if (expected < 0 || expected > static_cast<int>(kMaxFunctionInputParams)) {
        ThrowFakeluaException(std::format("FakeluaCallByName: function '{}' declares too many parameters ({}), max is {}", name, expected, kMaxFunctionInputParams));
    }
    const int fixed = is_vararg ? std::max(0, expected - 1) : expected;
    const bool last_is_multi = (raw_n > 0 && raw[raw_n - 1].type_ == static_cast<int>(VarType::Multi));
    if (is_vararg) {
        for (int i = 0; i < fixed; ++i) {
            packed[i] = (i < flat_count) ? flat[i] : interp_rt::Nil();
        }
        const int vararg_count = std::max(0, flat_count - fixed);
        CVar multi = inter::AllocMultiCVar(s, vararg_count);
        for (int i = 0; i < vararg_count; ++i) {
            inter::SetMultiCVarElement(multi, i, flat[fixed + i]);
        }
        packed[fixed] = multi;
        return expected;
    }
    if (!last_is_multi && flat_count != expected) {
        ThrowFakeluaException(std::format("FakeluaCallByName: function '{}' expects {} argument(s), got {}", name, expected, flat_count));
    }
    for (int i = 0; i < expected; ++i) {
        packed[i] = (i < flat_count) ? flat[i] : interp_rt::Nil();
    }
    return expected;
}

CVar CallUnitLocalProto(State *s, std::string_view name, FuncProto *callee, const CVar *raw, int nargs) {
    const bool last_is_multi = (nargs > 0 && raw[nargs - 1].type_ == static_cast<int>(VarType::Multi));
    if (FL_VM_LIKELY(!callee->is_vararg && !last_is_multi && nargs == callee->param_count)) {
        return InterpExecuteInContext(s, callee, raw, nargs, nullptr);
    }
    CVar flat[kMaxFunctionInputParams];
    const int nflat = FlattenByNameArgs(raw, nargs, flat);
    CVar packed[kMaxFunctionInputParams];
    const int n_dispatch = PackNamedCallArgs(s, name, callee->is_vararg, callee->param_count, raw, nargs, flat, nflat, packed);
    return InterpExecuteInContext(s, callee, packed, n_dispatch, nullptr);
}

// 在本 InterpreterExecuteT 帧内切到新的 INTERP 原型；需要换 HasBoxes 模板或扩容时走 trampoline。
// 成功且应继续分发返回 true（已更新 proto/cl/ip/stk）；应 return ret 则返回 false。
template<bool HasBoxes>
bool ApplyInterpTail(State *s, FuncProto *&proto, VarClosure *&cl, CVar *const stk, CVar **const boxp, size_t saved, const Inst *&ip, FuncProto *new_proto, VarClosure *new_cl, const CVar *args,
                     int arg_count, CVar &ret) {
    if (!new_proto) {
        ThrowFakeluaException("interpreter: null function prototype");
    }
    CVar copy[kMaxFunctionInputParams];
    for (int i = 0; i < arg_count; ++i) {
        copy[i] = args[i];
    }
    if (new_proto->uses_boxes && !HasBoxes) {
        RequestTailTrampoline(s, new_proto, new_cl, copy, arg_count);
        ret = {};
        return false;
    }
    auto &ist = s->GetInterpState();
    const size_t new_slots = static_cast<size_t>(std::max(new_proto->max_stack, new_proto->param_count)) + 8;
    const size_t need = saved + new_slots;
    // 不在本帧 realloc：父帧可能仍持有 data() 指针。容量不够就 trampoline（根帧）或报溢出。
    // 因此 stk/boxp 地址不变，热路径可以把它们当成不变指针。
    if (need > ist.stack.capacity()) {
        if (saved == 0) {
            RequestTailTrampoline(s, new_proto, new_cl, copy, arg_count);
            ret = {};
            return false;
        }
        ThrowFakeluaException("interpreter stack overflow");
    }
    if (HasBoxes && need > ist.boxes.capacity()) {
        if (ist.boxed_frames > 1) {
            ThrowFakeluaException("interpreter stack overflow");
        }
        RequestTailTrampoline(s, new_proto, new_cl, copy, arg_count);
        ret = {};
        return false;
    }
    if (need > ist.top) {
        ist.stack.resize(need);
    }
    ist.top = need;
    const int nparam = new_proto->param_count;
    // 形参马上覆盖，不必先清；只清剩余寄存器，避免脏局部漏到下一帧。
    if (new_slots > static_cast<size_t>(nparam)) {
        std::fill(stk + nparam, stk + new_slots, CVar{});
    }
    if (HasBoxes) {
        if (need > ist.boxes.size()) {
            ist.boxes.resize(need);
        }
        std::fill(boxp, boxp + new_slots, nullptr);
    }
    for (int i = 0; i < nparam; ++i) {
        stk[static_cast<size_t>(i)] = (i < arg_count) ? copy[i] : interp_rt::Nil();
    }
    proto = new_proto;
    cl = new_cl;
    if (proto->code.empty()) {
        ret = interp_rt::Nil();
        return false;
    }
    ip = proto->code.data();
    const char *file = new_proto->unit != nullptr ? new_proto->unit->file_name.c_str() : nullptr;
    s->RetargetTopLuaFrame(new_proto->name.c_str(), file);
    return true;
}

// 精确自尾调用：复用当前帧与 proto/cl，不做查表、装箱、整帧 memset。
// 参数先拷到 State 的 tail 暂存槽（可能与 R(0..) 重叠），再写形参并清空其余寄存器。
// 不用 InterpreterExecuteT 的栈上大数组，以免抬高非尾调用的 C 帧。
template<bool HasBoxes>
#if defined(__GNUC__)
__attribute__((always_inline))
#endif
inline bool ReuseFrameSelfTail(State *s, FuncProto *proto, CVar *const stk, CVar **const boxp, const Inst *&ip, int arg_base, int nargs) {
    CVar *const tmp = s->GetInterpState().tail.args;
    for (int i = 0; i < nargs; ++i) {
        tmp[i] = interp_rt::VmSlot<HasBoxes>(stk, boxp, arg_base + i);
    }
    const int nparam = proto->param_count;
    const int live = std::max(proto->max_stack, nparam);
    if (live > nparam) {
        std::fill(stk + nparam, stk + live, CVar{});
    }
    if (HasBoxes && boxp) {
        std::fill(boxp, boxp + live, nullptr);
    }
    for (int i = 0; i < nargs; ++i) {
        stk[static_cast<size_t>(i)] = tmp[i];
    }
    for (int i = nargs; i < nparam; ++i) {
        stk[static_cast<size_t>(i)] = interp_rt::Nil();
    }
    if (proto->code.empty()) {
        return false;
    }
    ip = proto->code.data();
    return true;
}

// 尾调用实现单独成函数，避免把 InterpreterExecuteT 热路径胀大、扰乱寄存器分配。
template<bool HasBoxes>
#if defined(__GNUC__)
__attribute__((noinline))
#endif
bool InterpDoTail(State *s, FuncProto *&proto, VarClosure *&cl, CVar *const stk, CVar **const boxp, size_t saved, const Inst *&ip, const Inst &inst, CVar &ret) {
    CVar fn = interp_rt::VmSlot<HasBoxes>(stk, boxp, inst.a);
    if (fn.type_ != static_cast<int>(VarType::Closure) || !fn.data_.cl) {
        ThrowFakeluaException("attempt to call a non-function value");
    }
    CVar call_args[kMaxFunctionInputParams];
    const int nargs = inst.b;
    if (nargs < 0 || nargs > static_cast<int>(kMaxFunctionInputParams)) {
        ThrowFakeluaException(std::format("interpreter: too many arguments ({}), max is {}", nargs, kMaxFunctionInputParams));
    }
    int nflat = 0;
    for (int i = 0; i < nargs; ++i) {
        CVar av = interp_rt::VmSlot<HasBoxes>(stk, boxp, inst.a + 1 + i);
        if (i == nargs - 1 && av.type_ == static_cast<int>(VarType::Multi)) {
            VarMulti *m = av.data_.m;
            const int extra = m ? static_cast<int>(m->GetCount()) : 0;
            if (nflat + extra > static_cast<int>(kMaxFunctionInputParams)) {
                ThrowFakeluaException(std::format("interpreter: too many arguments ({}), max is {}", nflat + extra, kMaxFunctionInputParams));
            }
            for (uint32_t j = 0; j < m->GetCount(); ++j) {
                call_args[nflat++] = m->GetVars()[j];
            }
        } else {
            call_args[nflat++] = interp_rt::UnboxMulti(av, 0);
        }
    }
    VarClosure *callee = fn.data_.cl;
    if (!IsInterpClosure(callee)) {
        ret = inter::DispatchCallClosure(s, callee, call_args, nflat, IsGccClosure(callee) ? JIT_GCC : (IsLlvmClosure(callee) ? JIT_LLVM : JIT_INTERP));
        return false;
    }
    CVar packed[kMaxFunctionInputParams];
    const int n_dispatch = PackClosureCallArgs(s, callee, call_args, nflat, packed);
    return ApplyInterpTail<HasBoxes>(s, proto, cl, stk, boxp, saved, ip, AsInterpProto(callee->func_ptr), callee, packed, n_dispatch, ret);
}

template<bool HasBoxes>
#if defined(__GNUC__)
__attribute__((noinline))
#endif
bool InterpDoTailName(State *s, FuncProto *&proto, VarClosure *&cl, CVar *const stk, CVar **const boxp, size_t saved, const Inst *&ip, const Inst &inst, CVar &ret) {
    const std::string_view name = ConstToName(proto->constants[static_cast<size_t>(inst.sbx)]);
    CVar raw[kMaxFunctionInputParams];
    const int nargs = inst.b;
    if (nargs < 0 || nargs > static_cast<int>(kMaxFunctionInputParams)) {
        ThrowFakeluaException(std::format("interpreter: too many arguments ({}) passed for function '{}', max is {}", nargs, name, kMaxFunctionInputParams));
    }
    for (int i = 0; i < nargs; ++i) {
        raw[i] = interp_rt::VmSlot<HasBoxes>(stk, boxp, inst.a + i);
    }
    if (const NamedCallTarget hit = ResolveNamedCall(s, proto, ip, inst, nargs, raw); hit.native_direct) {
        ret = InterpCallNativeDirect(s, hit.native, nargs == 0 ? nullptr : raw, nargs);
        return false;
    } else if (hit.direct) {
        return ApplyInterpTail<HasBoxes>(s, proto, cl, stk, boxp, saved, ip, hit.proto, nullptr, raw, nargs, ret);
    } else if (hit.native) {
        ret = InterpCallNativeSlow(s, hit.native, name, raw, nargs);
        return false;
    }
    if ((inst.c & kCallLocalUnit) != 0 && proto->unit) {
        if (const auto it = proto->unit->local_funcs.find(name); it != proto->unit->local_funcs.end() && it->second) {
            FuncProto *callee = it->second;
            CVar flat[kMaxFunctionInputParams];
            const int nflat = FlattenByNameArgs(raw, nargs, flat);
            CVar packed[kMaxFunctionInputParams];
            const int n_dispatch = PackNamedCallArgs(s, name, callee->is_vararg, callee->param_count, raw, nargs, flat, nflat, packed);
            return ApplyInterpTail<HasBoxes>(s, proto, cl, stk, boxp, saved, ip, callee, nullptr, packed, n_dispatch, ret);
        }
    }
    const VmFunction *fn = s->GetVM().FindFunction(name);
    if (fn) {
        void *addr = fn->GetAddr(JIT_INTERP);
        const bool is_vararg = fn->IsVararg();
        const int expected = fn->GetArgCount();
        CVar flat[kMaxFunctionInputParams];
        const int nflat = FlattenByNameArgs(raw, nargs, flat);
        CVar packed[kMaxFunctionInputParams];
        const int n_dispatch = PackNamedCallArgs(s, name, is_vararg, expected, raw, nargs, flat, nflat, packed);
        if (addr) {
            return ApplyInterpTail<HasBoxes>(s, proto, cl, stk, boxp, saved, ip, AsInterpProto(addr), nullptr, packed, n_dispatch, ret);
        }
        ret = CallByNameArgs(s, JIT_INTERP, name, nargs, raw);
        return false;
    }
    if (!s->GetVM().FindNativeFunction(name)) {
        ThrowFakeluaException(std::format("FakeluaCallByName: function '{}' not found", name));
    }
    ret = CallByNameArgs(s, JIT_INTERP, name, nargs, raw);
    return false;
}

template<bool HasBoxes>
#if defined(__GNUC__)
__attribute__((noinline))
#endif
bool InterpDoStrMethod(State *s, FuncProto *&proto, VarClosure *&cl, CVar *const stk, CVar **const boxp, size_t saved, const Inst *&ip, const Inst &inst, CVar &ret) {
    const size_t kidx = static_cast<size_t>(inst.sbx);
    const std::string_view full_name = ConstToName(proto->constants[kidx + 1]);
    const int nargs = inst.b;
    if (nargs < 1 || nargs > static_cast<int>(kMaxFunctionInputParams)) {
        ThrowFakeluaException(std::format("interpreter: too many arguments ({}) passed for function '{}', max is {}", nargs, full_name, kMaxFunctionInputParams));
    }
    const CVar self = interp_rt::VmSlot<HasBoxes>(stk, boxp, inst.a);
    if (self.type_ == interp_rt::kTable) {
        const CVar key = proto->constants[kidx];
        const CVar fn = table::TableHelper::GetTable(s, self, key);
        if (fn.type_ != static_cast<int>(VarType::Closure) || !fn.data_.cl) {
            ThrowFakeluaException("attempt to call a non-function value");
        }
        CVar call_args[kMaxFunctionInputParams];
        int nflat = 0;
        call_args[nflat++] = interp_rt::UnboxMulti(self, 0);
        for (int i = 1; i < nargs; ++i) {
            CVar av = interp_rt::VmSlot<HasBoxes>(stk, boxp, inst.a + i);
            if (i == nargs - 1 && av.type_ == static_cast<int>(VarType::Multi)) {
                VarMulti *m = av.data_.m;
                const int extra = m ? static_cast<int>(m->GetCount()) : 0;
                if (nflat + extra > static_cast<int>(kMaxFunctionInputParams)) {
                    ThrowFakeluaException(std::format("interpreter: too many arguments ({}), max is {}", nflat + extra, kMaxFunctionInputParams));
                }
                if (m) {
                    for (uint32_t j = 0; j < m->GetCount(); ++j) {
                        call_args[nflat++] = m->GetVars()[j];
                    }
                }
            } else {
                call_args[nflat++] = interp_rt::UnboxMulti(av, 0);
            }
        }
        VarClosure *callee = fn.data_.cl;
        if (inst.c == kStrMethodTail) {
            if (!IsInterpClosure(callee)) {
                ret = inter::DispatchCallClosure(s, callee, call_args, nflat, IsGccClosure(callee) ? JIT_GCC : (IsLlvmClosure(callee) ? JIT_LLVM : JIT_INTERP));
                return false;
            }
            CVar packed[kMaxFunctionInputParams];
            const int n_dispatch = PackClosureCallArgs(s, callee, call_args, nflat, packed);
            return ApplyInterpTail<HasBoxes>(s, proto, cl, stk, boxp, saved, ip, AsInterpProto(callee->func_ptr), callee, packed, n_dispatch, ret);
        }
        CVar mret;
        if (IsInterpClosure(callee) && !callee->is_vararg && callee->expected_arg_count == nflat && nflat <= static_cast<int>(kMaxFunctionInputParams)) {
            mret = InterpExecuteInContext(s, AsInterpProto(callee->func_ptr), call_args, nflat, callee);
        } else {
            mret = inter::DispatchCallClosure(s, callee, call_args, nflat, IsGccClosure(callee) ? JIT_GCC : (IsLlvmClosure(callee) ? JIT_LLVM : JIT_INTERP));
        }
        interp_rt::VmWrite<HasBoxes>(stk, boxp, inst.a, inst.c == 0 ? mret : interp_rt::UnboxMulti(mret, 0));
        return true;
    }

    CVar raw[kMaxFunctionInputParams];
    for (int i = 0; i < nargs; ++i) {
        raw[i] = interp_rt::VmSlot<HasBoxes>(stk, boxp, inst.a + i);
    }
    if (inst.c == kStrMethodTail) {
        const VmFunction *fn = s->GetVM().FindFunction(full_name);
        if (fn) {
            void *addr = fn->GetAddr(JIT_INTERP);
            if (addr) {
                CVar flat[kMaxFunctionInputParams];
                const int nflat = FlattenByNameArgs(raw, nargs, flat);
                CVar packed[kMaxFunctionInputParams];
                const int n_dispatch = PackNamedCallArgs(s, full_name, fn->IsVararg(), fn->GetArgCount(), raw, nargs, flat, nflat, packed);
                return ApplyInterpTail<HasBoxes>(s, proto, cl, stk, boxp, saved, ip, AsInterpProto(addr), nullptr, packed, n_dispatch, ret);
            }
        }
        ret = CallByNameArgs(s, JIT_INTERP, full_name, nargs, raw);
        return false;
    }
    CVar sret;
    if (!TryInterpNamedCall(s, full_name, raw, nargs, sret)) {
        sret = CallByNameArgs(s, JIT_INTERP, full_name, nargs, raw);
    }
    interp_rt::VmWrite<HasBoxes>(stk, boxp, inst.a, inst.c == 0 ? sret : interp_rt::UnboxMulti(sret, 0));
    return true;
}

constexpr size_t kInterpStackReserve = 262144;// 4 MiB of CVar; nested realloc would invalidate parent pointers

struct InterpFrame {
    InterpState &ist;
    size_t saved;
    CVar *stk;
    CVar **boxp;

    InterpFrame(InterpState &interp_state, size_t nslots, bool want_boxes) : ist(interp_state) {
        saved = ist.top;
        const size_t need = saved + nslots;
        if (ist.stack.capacity() < kInterpStackReserve) {
            ist.stack.reserve(kInterpStackReserve);
        }
        if (need > ist.stack.capacity()) {
            if (saved != 0) {
                ThrowFakeluaException("interpreter stack overflow");
            }
            ist.stack.reserve(std::max(need, kInterpStackReserve));
        }
        ist.stack.resize(need);
        stk = ist.stack.data() + saved;
        std::fill(stk, stk + nslots, CVar{});
        if (want_boxes) {
            // 父帧没开 boxes 时可以 realloc；有活着的 boxp 时只能用已 reserve 的容量。
            if (need > ist.boxes.capacity()) {
                if (ist.boxed_frames != 0) {
                    ThrowFakeluaException("interpreter stack overflow");
                }
                ist.boxes.reserve(std::max(need, kInterpStackReserve));
            }
            ist.boxes.resize(need);
            boxp = ist.boxes.data() + saved;
            std::fill(boxp, boxp + nslots, nullptr);
            ++ist.boxed_frames;
        } else {
            boxp = nullptr;
        }
        ist.top = need;
    }

    ~InterpFrame() {
        if (boxp) {
            --ist.boxed_frames;
        }
        ist.top = saved;
    }
};

template<bool HasBoxes>
#if defined(__GNUC__)
__attribute__((hot))
#endif
CVar InterpreterExecuteT(State *s, FuncProto *proto, const CVar *args, int arg_count, VarClosure *cl) {
    const int max_stack = std::max(proto->max_stack, proto->param_count);
    InterpFrame frame(s->GetInterpState(), static_cast<size_t>(max_stack) + 8, HasBoxes);
    CVar *const stk = frame.stk;
    CVar **const boxp [[maybe_unused]] = frame.boxp;
#define VM_R(r) ::fakelua::interp_rt::VmSlot<HasBoxes>(stk, boxp, (r))
#define VM_W(r, v) ::fakelua::interp_rt::VmWrite<HasBoxes>(stk, boxp, (r), (v))

    for (int i = 0; i < proto->param_count; ++i) {
        stk[static_cast<size_t>(i)] = (i < arg_count && args) ? args[i] : interp_rt::Nil();
    }

    const Inst *ip = proto->code.empty() ? nullptr : proto->code.data();
    Inst inst{};
    InterpLuaStackFrame lua_frame(s, proto);

    // ip 是本帧的局部量，catch 里读到的就是抛出时正在执行的那条指令，
    // 所以补位置不需要在热路径上为每个指令先存一份。
    try {

        // GNU/Clang：token-threading（computed goto）。字节码由 codegen 保证以 RETURN
        // 结尾、跳转落在函数内，热路径不再做 pc 越界 / 未知 opcode 检查。
#if defined(__GNUC__)
#define FAKELUA_OP_LABEL_ADDR(name) &&L_OP_##name,
        static const void *const kDispatch[] = {FAKELUA_FOR_EACH_OP(FAKELUA_OP_LABEL_ADDR)};
#undef FAKELUA_OP_LABEL_ADDR
        static_assert(sizeof(kDispatch) / sizeof(kDispatch[0]) == static_cast<size_t>(Op::COUNT));
        const void *const *const dispatch = kDispatch;
#define VM_DISPATCH_NEXT()                                                                                                                                                                             \
    do {                                                                                                                                                                                               \
        inst = *ip++;                                                                                                                                                                                  \
        goto *dispatch[static_cast<uint8_t>(inst.op)];                                                                                                                                                 \
    } while (0)
#define VM_CASE(name) L_OP_##name:
        if (!ip) {
            return interp_rt::Nil();
        }
        VM_DISPATCH_NEXT();
#else
#define VM_DISPATCH_NEXT() goto vm_switch_dispatch
#define VM_CASE(name) case Op::name:
    vm_switch_dispatch:
        if (!ip) {
            return interp_rt::Nil();
        }
        inst = *ip++;
        switch (inst.op) {
#endif

        VM_CASE(MOVE) {
            VM_W(inst.a, VM_R(inst.b));
            VM_DISPATCH_NEXT();
        }
        VM_CASE(LOADK) {
            VM_W(inst.a, proto->constants[static_cast<size_t>(inst.sbx)]);
            VM_DISPATCH_NEXT();
        }
        VM_CASE(LOADNIL) {
            VM_W(inst.a, interp_rt::Nil());
            VM_DISPATCH_NEXT();
        }
        VM_CASE(LOADBOOL) {
            VM_W(inst.a, interp_rt::Bool(inst.b != 0));
            VM_DISPATCH_NEXT();
        }
        VM_CASE(GETGLOBAL) {
            VM_W(inst.a, LookupGlobal(proto, ConstToName(proto->constants[static_cast<size_t>(inst.sbx)])));
            VM_DISPATCH_NEXT();
        }
        VM_CASE(SETGLOBAL) {
            SetGlobal(proto, ConstToName(proto->constants[static_cast<size_t>(inst.sbx)]), VM_R(inst.a));
            VM_DISPATCH_NEXT();
        }
        VM_CASE(GETUPVAL) {
            if (!cl || inst.b >= static_cast<uint16_t>(cl->upvalue_count) || !cl->upvalues[inst.b]) {
                VM_W(inst.a, interp_rt::Nil());
            } else {
                CVar uv = *cl->upvalues[inst.b];
                uv.flag_ &= ~interp_rt::kConstBoxFlag;
                VM_W(inst.a, uv);
            }
            VM_DISPATCH_NEXT();
        }
        VM_CASE(SETUPVAL) {
            if (cl && inst.b < static_cast<uint16_t>(cl->upvalue_count) && cl->upvalues[inst.b]) {
                CVar *const box = cl->upvalues[inst.b];
                CVar v = VM_R(inst.a);
                if (FL_VM_UNLIKELY((box->flag_ & interp_rt::kConstBoxFlag) != 0)) {
                    if (!s->InterpConstAlloc()) {
                        v = PromoteConstBoxValue(s, v);
                    }
                    v.flag_ |= interp_rt::kConstBoxFlag;
                }
                *box = v;
            }
            VM_DISPATCH_NEXT();
        }
        VM_CASE(GETTABLE) {
            const CVar &t = VM_R(inst.b);
            const CVar &k = VM_R(inst.c);
            if (FL_VM_LIKELY(t.type_ == interp_rt::kTable && t.data_.t != nullptr)) {
                const VarTable *const tbl = t.data_.t;
                if (k.type_ == interp_rt::kInt) {
                    const uint64_t idx = static_cast<uint64_t>(k.data_.i) - 1;
                    if (FL_VM_LIKELY(idx < tbl->arr_size_)) {
                        VM_W(inst.a, tbl->arr_[idx]);
                        VM_DISPATCH_NEXT();
                    }
                    if (tbl->spec_get == nullptr && tbl->spec_count == 0 && tbl->bucket_count_ == 0) {
                        const int64_t ki = k.data_.i;
                        const uint32_t n = tbl->count_;
                        for (uint32_t i = 0; i < n; ++i) {
                            const auto &qd = tbl->quick_data_[i];
                            if (qd.key.type_ == interp_rt::kInt && qd.key.data_.i == ki) {
                                VM_W(inst.a, qd.val);
                                VM_DISPATCH_NEXT();
                            }
                        }
                        VM_W(inst.a, interp_rt::Nil());
                        VM_DISPATCH_NEXT();
                    }
                } else if (k.type_ == interp_rt::kStringId && tbl->spec_get == nullptr && tbl->spec_count == 0 && tbl->bucket_count_ == 0) {
                    const int64_t sid = k.data_.i;
                    const uint32_t h = sid != 0 ? reinterpret_cast<const VarString *>(sid)->CachedHash() : 0u;
                    if (FL_VM_LIKELY(h != 0)) {
                        const uint32_t n = tbl->count_;
                        bool hash_miss = true;
                        for (uint32_t i = 0; i < n; ++i) {
                            const auto &qd = tbl->quick_data_[i];
                            if (qd.hash == h) {
                                if (FL_VM_LIKELY(qd.key.type_ == interp_rt::kStringId && qd.key.data_.i == sid)) {
                                    VM_W(inst.a, qd.val);
                                    VM_DISPATCH_NEXT();
                                }
                                hash_miss = false;
                                break;
                            }
                        }
                        if (FL_VM_LIKELY(hash_miss)) {
                            VM_W(inst.a, interp_rt::Nil());
                            VM_DISPATCH_NEXT();
                        }
                    }
                }
            }
            VM_W(inst.a, InterpGetTableSlow(s, t, k));
            VM_DISPATCH_NEXT();
        }
        VM_CASE(SETTABLE) {
            const CVar &t = VM_R(inst.a);
            const CVar &k = VM_R(inst.b);
            const CVar &v = VM_R(inst.c);
            if (FL_VM_LIKELY(t.type_ == interp_rt::kTable && (t.flag_ & interp_rt::kConstFlag) == 0 && t.data_.t != nullptr)) {
                VarTable *const tbl = t.data_.t;
                if (k.type_ == interp_rt::kInt) {
                    const uint64_t idx = static_cast<uint64_t>(k.data_.i) - 1;
                    if (FL_VM_LIKELY(idx < tbl->arr_size_)) {
                        if (FL_VM_LIKELY(v.type_ != interp_rt::kNil && tbl->arr_[idx].type_ != interp_rt::kNil)) {
                            tbl->arr_[idx] = v;
                            VM_DISPATCH_NEXT();
                        }
                    } else if (idx == tbl->arr_size_ && tbl->arr_size_ < tbl->arr_cap_ && tbl->count_ == 0 && v.type_ != interp_rt::kNil) {
                        // spec tables never allocate arr_, so arr_cap_ > 0 guarantees a plain table;
                        // count_ == 0 guarantees no hash entries follow arr_size_ for migration or #t.
                        tbl->arr_[idx] = v;
                        tbl->arr_size_ = static_cast<uint32_t>(idx) + 1;
                        if (tbl->seq_len_valid_ != 0 && tbl->seq_len_ == static_cast<int64_t>(idx)) {
                            tbl->seq_len_ = k.data_.i;
                        }
                        VM_DISPATCH_NEXT();
                    }
                } else if (k.type_ == interp_rt::kStringId && v.type_ != interp_rt::kNil && tbl->spec_set == nullptr && tbl->spec_count == 0 && tbl->bucket_count_ == 0) {
                    const int64_t sid = k.data_.i;
                    const uint32_t h = sid != 0 ? reinterpret_cast<const VarString *>(sid)->CachedHash() : 0u;
                    if (FL_VM_LIKELY(h != 0)) {
                        const uint32_t n = tbl->count_;
                        bool hash_miss = true;
                        for (uint32_t i = 0; i < n; ++i) {
                            auto &qd = tbl->quick_data_[i];
                            if (qd.hash == h) {
                                if (FL_VM_LIKELY(qd.key.type_ == interp_rt::kStringId && qd.key.data_.i == sid)) {
                                    static_cast<CVar &>(qd.val) = v;
                                    VM_DISPATCH_NEXT();
                                }
                                hash_miss = false;
                                break;
                            }
                        }
                        if (FL_VM_LIKELY(hash_miss && n < VarTable::QUICK_DATA_SIZE)) {
                            auto &qd = tbl->quick_data_[n];
                            static_cast<CVar &>(qd.key) = k;
                            static_cast<CVar &>(qd.val) = v;
                            qd.hash = h;
                            tbl->count_ = n + 1;
                            VM_DISPATCH_NEXT();
                        }
                    }
                }
            }
            InterpSetTableSlow(s, t, k, v);
            VM_DISPATCH_NEXT();
        }
        VM_CASE(NEWTABLE) {
            VM_W(inst.a, interp_rt::NewTable(s));
            VM_DISPATCH_NEXT();
        }
        VM_CASE(NEWBOX) {
            if constexpr (!HasBoxes) {
                ThrowFakeluaException("interpreter: NEWBOX without boxes");
            } else {
                auto *box = static_cast<CVar *>(interp_rt::Alloc(s, sizeof(CVar)));
                *box = VM_R(inst.a);
                if (s->InterpConstAlloc()) {
                    box->flag_ |= interp_rt::kConstBoxFlag;
                } else {
                    box->flag_ &= ~interp_rt::kConstBoxFlag;
                }
                boxp[inst.a] = box;
            }
            VM_DISPATCH_NEXT();
        }
        VM_CASE(ADD) {
            FL_VM_ARITH_INT(HasBoxes, stk, boxp, inst.a, inst.b, inst.c, add, interp_rt::BinAdd);
            VM_DISPATCH_NEXT();
        }
        VM_CASE(SUB) {
            FL_VM_ARITH_INT(HasBoxes, stk, boxp, inst.a, inst.b, inst.c, sub, interp_rt::BinSub);
            VM_DISPATCH_NEXT();
        }
        VM_CASE(MUL) {
            FL_VM_ARITH_INT(HasBoxes, stk, boxp, inst.a, inst.b, inst.c, mul, interp_rt::BinMul);
            VM_DISPATCH_NEXT();
        }
        VM_CASE(DIV) {
            FL_VM_BINOP(HasBoxes, stk, boxp, inst.a, inst.b, inst.c, interp_rt::BinDiv);
            VM_DISPATCH_NEXT();
        }
        VM_CASE(IDIV) {
            FL_VM_BINOP(HasBoxes, stk, boxp, inst.a, inst.b, inst.c, interp_rt::BinIdiv);
            VM_DISPATCH_NEXT();
        }
        VM_CASE(MOD) {
            FL_VM_BINOP(HasBoxes, stk, boxp, inst.a, inst.b, inst.c, interp_rt::BinMod);
            VM_DISPATCH_NEXT();
        }
        VM_CASE(POW) {
            FL_VM_BINOP(HasBoxes, stk, boxp, inst.a, inst.b, inst.c, interp_rt::BinPow);
            VM_DISPATCH_NEXT();
        }
        VM_CASE(BAND) {
            FL_VM_BINOP(HasBoxes, stk, boxp, inst.a, inst.b, inst.c, interp_rt::BinBand);
            VM_DISPATCH_NEXT();
        }
        VM_CASE(BXOR) {
            FL_VM_BINOP(HasBoxes, stk, boxp, inst.a, inst.b, inst.c, interp_rt::BinBxor);
            VM_DISPATCH_NEXT();
        }
        VM_CASE(BOR) {
            FL_VM_BINOP(HasBoxes, stk, boxp, inst.a, inst.b, inst.c, interp_rt::BinBor);
            VM_DISPATCH_NEXT();
        }
        VM_CASE(SHL) {
            FL_VM_BINOP(HasBoxes, stk, boxp, inst.a, inst.b, inst.c, interp_rt::BinShl);
            VM_DISPATCH_NEXT();
        }
        VM_CASE(SHR) {
            FL_VM_BINOP(HasBoxes, stk, boxp, inst.a, inst.b, inst.c, interp_rt::BinShr);
            VM_DISPATCH_NEXT();
        }
        VM_CASE(CONCAT) {
            VM_W(inst.a, interp_rt::BinConcat(s, VM_R(inst.b), VM_R(inst.c)));
            VM_DISPATCH_NEXT();
        }
        VM_CASE(UNM) {
            FL_VM_UNOP(HasBoxes, stk, boxp, inst.a, inst.b, interp_rt::UnMinus);
            VM_DISPATCH_NEXT();
        }
        VM_CASE(NOT) {
            FL_VM_UNOP(HasBoxes, stk, boxp, inst.a, inst.b, interp_rt::UnNot);
            VM_DISPATCH_NEXT();
        }
        VM_CASE(LEN) {
            FL_VM_UNOP(HasBoxes, stk, boxp, inst.a, inst.b, interp_rt::UnLen);
            VM_DISPATCH_NEXT();
        }
        VM_CASE(BNOT) {
            FL_VM_UNOP(HasBoxes, stk, boxp, inst.a, inst.b, interp_rt::UnBnot);
            VM_DISPATCH_NEXT();
        }
        VM_CASE(EQ) {
            const CVar &lb = VM_R(inst.b);
            const CVar &lc = VM_R(inst.c);
            if (FL_VM_LIKELY(lb.type_ == interp_rt::kInt && lc.type_ == interp_rt::kInt)) {
                VM_W(inst.a, interp_rt::Bool(lb.data_.i == lc.data_.i));
            } else {
                VM_W(inst.a, interp_rt::Bool(interp_rt::IsEqual(lb, lc)));
            }
            VM_DISPATCH_NEXT();
        }
        VM_CASE(LT) {
            FL_VM_BINOP(HasBoxes, stk, boxp, inst.a, inst.b, inst.c, interp_rt::CmpLt);
            VM_DISPATCH_NEXT();
        }
        VM_CASE(LE) {
            FL_VM_BINOP(HasBoxes, stk, boxp, inst.a, inst.b, inst.c, interp_rt::CmpLe);
            VM_DISPATCH_NEXT();
        }
        VM_CASE(TESTJMP) {
            if (interp_rt::IsTrue(VM_R(inst.a)) == (inst.b != 0)) {
                ip += inst.sbx;
            }
            VM_DISPATCH_NEXT();
        }
        VM_CASE(JMP) {
            ip += inst.sbx;
            VM_DISPATCH_NEXT();
        }
        VM_CASE(CALL) {
            NoteInterpCallLine(s, proto, ip);
            CVar fn = VM_R(inst.a);
            if (fn.type_ != static_cast<int>(VarType::Closure) || !fn.data_.cl) {
                ThrowFakeluaException("attempt to call a non-function value");
            }
            CVar call_args[kMaxFunctionInputParams];
            const int nargs = inst.b;
            if (nargs < 0 || nargs > static_cast<int>(kMaxFunctionInputParams)) {
                ThrowFakeluaException(std::format("interpreter: too many arguments ({}), max is {}", nargs, kMaxFunctionInputParams));
            }
            int nflat = 0;
            for (int i = 0; i < nargs; ++i) {
                CVar av = VM_R(inst.a + 1 + i);
                if (i == nargs - 1 && av.type_ == static_cast<int>(VarType::Multi)) {
                    VarMulti *m = av.data_.m;
                    const int extra = m ? static_cast<int>(m->GetCount()) : 0;
                    if (nflat + extra > static_cast<int>(kMaxFunctionInputParams)) {
                        ThrowFakeluaException(std::format("interpreter: too many arguments ({}), max is {}", nflat + extra, kMaxFunctionInputParams));
                    }
                    for (uint32_t j = 0; j < m->GetCount(); ++j) {
                        call_args[nflat++] = m->GetVars()[j];
                    }
                } else {
                    call_args[nflat++] = interp_rt::UnboxMulti(av, 0);
                }
            }
            CVar ret;
            VarClosure *callee = fn.data_.cl;
            // 解释器闭包且非变参、实参个数正好等于形参时，直接 InterpreterExecute，
            // 跳过 DispatchCallClosure 的再装箱与 LuaLocScope。其余情况（变参、少参/多参、
            // load() 源码闭包、TCC/GCC 闭包）仍走原来的 DispatchCallClosure。
            if (IsInterpClosure(callee) && !callee->is_vararg && callee->expected_arg_count == nflat && nflat <= static_cast<int>(kMaxFunctionInputParams)) {
                ret = InterpExecuteInContext(s, AsInterpProto(callee->func_ptr), call_args, nflat, callee);
            } else {
                ret = inter::DispatchCallClosure(s, callee, call_args, nflat, IsGccClosure(callee) ? JIT_GCC : (IsLlvmClosure(callee) ? JIT_LLVM : JIT_INTERP));
            }
            VM_W(inst.a, inst.c == 0 ? ret : interp_rt::UnboxMulti(ret, 0));
            VM_DISPATCH_NEXT();
        }
        VM_CASE(CALLNAME) {
            NoteInterpCallLine(s, proto, ip);
            // ConstToName 返回 string_view（interned，不一定带 NUL）。成功路径不再堆分配
            // std::string；报错走 std::format 的 string_view，仅在 CallByNameImpl 的失败路径
            // 才可能分配。
            {
                CVar call_args[kMaxFunctionInputParams];
                const int nargs = inst.b;
                if (nargs < 0 || nargs > static_cast<int>(kMaxFunctionInputParams)) {
                    const std::string_view name = ConstToName(proto->constants[static_cast<size_t>(inst.sbx)]);
                    ThrowFakeluaException(std::format("interpreter: too many arguments ({}) passed for function '{}', max is {}", nargs, name, kMaxFunctionInputParams));
                }
                for (int i = 0; i < nargs; ++i) {
                    call_args[i] = VM_R(inst.a + i);
                }
                CVar ret;
                const NamedCallTarget hit = ResolveNamedCall(s, proto, ip, inst, nargs, call_args);
                if (hit.native_direct) {
                    ret = InterpCallNativeDirect(s, hit.native, nargs == 0 ? nullptr : call_args, nargs);
                } else if (hit.direct) {
                    ret = InterpExecuteInContext(s, hit.proto, nargs == 0 ? nullptr : call_args, nargs, nullptr);
                } else if (hit.native) {
                    const std::string_view name = ConstToName(proto->constants[static_cast<size_t>(inst.sbx)]);
                    ret = InterpCallNativeSlow(s, hit.native, name, call_args, nargs);
                } else {
                    const std::string_view name = ConstToName(proto->constants[static_cast<size_t>(inst.sbx)]);
                    if (hit.proto) {
                        ret = CallUnitLocalProto(s, name, hit.proto, call_args, nargs);
                    } else if (!TryInterpNamedCall(s, name, call_args, nargs, ret)) {
                        ret = CallByNameArgs(s, JIT_INTERP, name, nargs, call_args);
                    }
                }
                VM_W(inst.a, (inst.c & 1) == 0 ? ret : interp_rt::UnboxMulti(ret, 0));
            }
            VM_DISPATCH_NEXT();
        }
        VM_CASE(TAIL) {
            NoteInterpCallLine(s, proto, ip);
            if (inst.c == kTailSelfExact) {
                // 本函数精确自尾调用：保持 cl，直接重置 ip。
                if (ReuseFrameSelfTail<HasBoxes>(s, proto, stk, boxp, ip, inst.a + 1, inst.b)) {
                    VM_DISPATCH_NEXT();
                }
                return interp_rt::Nil();
            }
            CVar ret{};
            const bool cont = InterpDoTail<HasBoxes>(s, proto, cl, stk, boxp, frame.saved, ip, inst, ret);
            if (cont) {
                VM_DISPATCH_NEXT();
            }
            return ret;
        }
        VM_CASE(TAILNAME) {
            NoteInterpCallLine(s, proto, ip);
            if ((inst.c & kTailSelfExact) != 0) {
                bool self_ok = (inst.c & kCallLocalUnit) != 0;
                if (!self_ok) {
                    const uint64_t cur_ver = *s->GetVM().VersionPtr();
                    if (FL_VM_LIKELY(cur_ver == proto->self_tail_vm_version)) {
                        self_ok = true;
                    } else {
                        const std::string_view name = ConstToName(proto->constants[static_cast<size_t>(inst.sbx)]);
                        const VmFunction *fn = s->GetVM().FindFunction(name);
                        if (fn && fn->GetAddr(JIT_INTERP) == TagInterpProto(proto)) {
                            proto->self_tail_vm_version = cur_ver;
                            self_ok = true;
                        }
                    }
                }
                if (FL_VM_LIKELY(self_ok)) {
                    if (ReuseFrameSelfTail<HasBoxes>(s, proto, stk, boxp, ip, inst.a, inst.b)) {
                        VM_DISPATCH_NEXT();
                    }
                    return interp_rt::Nil();
                }
            }
            CVar ret{};
            const bool cont = InterpDoTailName<HasBoxes>(s, proto, cl, stk, boxp, frame.saved, ip, inst, ret);
            if (cont) {
                VM_DISPATCH_NEXT();
            }
            return ret;
        }
        VM_CASE(RETURN) {
            CVar ret = VM_R(inst.a);
            return inst.b == 0 ? ret : interp_rt::UnboxMulti(ret, 0);
        }
        VM_CASE(CLOSURE) {
            {
                FuncProto *child = proto->child_protos[static_cast<size_t>(inst.sbx)];
                const int nup = static_cast<int>(child->upvalues.size());
                constexpr int kStackUpvalues = 16;
                CVar *stack_up[kStackUpvalues];
                std::vector<CVar *> heap_up;
                CVar **upbufs = nullptr;
                if (nup > 0) {
                    if (nup <= kStackUpvalues) {
                        upbufs = stack_up;
                    } else {
                        heap_up.assign(static_cast<size_t>(nup), nullptr);
                        upbufs = heap_up.data();
                    }
                }
                for (int i = 0; i < nup; ++i) {
                    const auto &uv = child->upvalues[static_cast<size_t>(i)];
                    if (uv.in_stack) {
                        if constexpr (!HasBoxes) {
                            ThrowFakeluaException("interpreter: captured local without boxes");
                        } else {
                            if (!boxp[uv.idx]) {
                                auto *box = static_cast<CVar *>(interp_rt::Alloc(s, sizeof(CVar)));
                                *box = VM_R(uv.idx);
                                if (s->InterpConstAlloc()) {
                                    box->flag_ |= interp_rt::kConstBoxFlag;
                                } else {
                                    box->flag_ &= ~interp_rt::kConstBoxFlag;
                                }
                                boxp[uv.idx] = box;
                            }
                            upbufs[i] = boxp[uv.idx];
                        }
                    } else {
                        upbufs[i] = (cl && uv.idx < static_cast<uint16_t>(cl->upvalue_count)) ? cl->upvalues[uv.idx] : nullptr;
                    }
                }
                VM_W(inst.a, interp_rt::MakeClosure(s, TagInterpProto(child), nup, child->param_count, child->is_vararg, nup == 0 ? nullptr : upbufs));
            }
            VM_DISPATCH_NEXT();
        }
        VM_CASE(SETLIST) {
            interp_rt::TableExpandMulti(s, VM_R(inst.a), inst.sbx, VM_R(inst.c));
            VM_DISPATCH_NEXT();
        }
        VM_CASE(TABENT) {
            CVar idxv = VM_R(inst.sbx);
            uint32_t idx = 0;
            if (idxv.type_ == static_cast<int>(VarType::Int) && idxv.data_.i >= 0) {
                idx = static_cast<uint32_t>(idxv.data_.i);
            }
            CVar k, v;
            if (!interp_rt::TableEntry(VM_R(inst.a), idx, k, v)) {
                k = interp_rt::Nil();
                v = interp_rt::Nil();
            }
            VM_W(inst.b, k);
            VM_W(inst.c, v);
            VM_DISPATCH_NEXT();
        }
        VM_CASE(TABCOUNT) {
            VM_W(inst.a, interp_rt::Int(static_cast<int64_t>(interp_rt::TableEntryCount(VM_R(inst.b)))));
            VM_DISPATCH_NEXT();
        }
        VM_CASE(UNBOX) {
            VM_W(inst.a, interp_rt::UnboxMulti(VM_R(inst.b), inst.c));
            VM_DISPATCH_NEXT();
        }
        VM_CASE(MAKEMULTI) {
            VM_W(inst.a, InterpMakeMulti<HasBoxes>(s, stk, boxp, inst.a, inst.b));
            VM_DISPATCH_NEXT();
        }
        VM_CASE(COMBINE) {
            VM_W(inst.a, InterpCombineMulti<HasBoxes>(s, stk, boxp, inst.a, inst.b));
            VM_DISPATCH_NEXT();
        }
        VM_CASE(THROW) {
            const CVar msg = proto->constants[static_cast<size_t>(inst.sbx)];
            ThrowFakeluaException(std::string(ConstToName(msg)));
        }
        VM_CASE(FORPREP) {
            const int base = inst.a;
            CVar ctrl = VM_R(base);
            CVar limit = VM_R(base + 1);
            CVar step = VM_R(base + 2);
            CVar loopv{};
            if (interp_rt::ForPrep(ctrl, limit, step, loopv)) {
                stk[base + 3] = loopv;
                interp_rt::VmClearBox<HasBoxes>(boxp, base + 3);
                ip += inst.sbx;
            } else {
                VM_W(base, ctrl);
                VM_W(base + 1, limit);
                VM_W(base + 2, step);
                stk[base + 3] = loopv;
                interp_rt::VmClearBox<HasBoxes>(boxp, base + 3);
            }
            VM_DISPATCH_NEXT();
        }
        VM_CASE(FORLOOP) {
            const int base = inst.a;
            const CVar &step = VM_R(base + 2);
            if (FL_VM_LIKELY(step.type_ == interp_rt::kInt)) {
                const uint64_t count = static_cast<uint64_t>(VM_R(base + 1).data_.i);
                if (count > 0) {
                    interp_rt::VmWriteInt<HasBoxes>(stk, boxp, base + 1, static_cast<int64_t>(count - 1));
                    const int64_t newidx = static_cast<int64_t>(static_cast<uint64_t>(VM_R(base).data_.i) + static_cast<uint64_t>(step.data_.i));
                    interp_rt::VmWriteInt<HasBoxes>(stk, boxp, base, newidx);
                    stk[base + 3] = stk[base];
                    interp_rt::VmClearBox<HasBoxes>(boxp, base + 3);
                    ip += inst.sbx;
                }
                VM_DISPATCH_NEXT();
            }
            CVar ctrl = VM_R(base);
            const CVar &limit = VM_R(base + 1);
            VM_W(base, interp_rt::BinAdd(ctrl, step));
            if (interp_rt::ForLoopInRange(VM_R(base), limit, step)) {
                stk[base + 3] = VM_R(base);
                interp_rt::VmClearBox<HasBoxes>(boxp, base + 3);
                ip += inst.sbx;
            }
            VM_DISPATCH_NEXT();
        }
        VM_CASE(STRMETHOD) {
            NoteInterpCallLine(s, proto, ip);
            CVar ret{};
            if (InterpDoStrMethod<HasBoxes>(s, proto, cl, stk, boxp, frame.saved, ip, inst, ret)) {
                VM_DISPATCH_NEXT();
            }
            return ret;
        }

#if !defined(__GNUC__)
        default:
            ThrowFakeluaException("interpreter: unknown opcode");
    }
#endif
}

catch (FakeluaException &e) {
    AnnotateInterpLocation(s, proto, ip, e);
    throw;
}

#undef VM_DISPATCH_NEXT
#undef VM_CASE
#undef VM_R
#undef VM_W
}

}// namespace

CVar InterpreterExecute(State *s, FuncProto *proto, const CVar *args, int arg_count, VarClosure *cl) {
    if (!proto) {
        ThrowFakeluaException("interpreter: null function prototype");
    }
    auto &tail = s->GetInterpState().tail;
    // 热路径与引入尾调用前相同：一次 ExecuteT 后直接返回。
    // 仅在需要换 HasBoxes 模板或根帧重新 reserve 时，才用 State 内的 tail 槽循环再进入（C 栈深度仍为 1）。
    CVar ret = proto->uses_boxes ? InterpreterExecuteT<true>(s, proto, args, arg_count, cl) : InterpreterExecuteT<false>(s, proto, args, arg_count, cl);
    while (UNLIKELY(tail.pending)) {
        proto = tail.proto;
        cl = tail.cl;
        arg_count = tail.arg_count;
        args = tail.args;
        tail.pending = false;
        ret = proto->uses_boxes ? InterpreterExecuteT<true>(s, proto, args, arg_count, cl) : InterpreterExecuteT<false>(s, proto, args, arg_count, cl);
    }
    return ret;
}

extern "C" __attribute__((used)) CVar FakeluaInterpCall(State *state, VarClosure *cl, int arg_num, const CVar *args) {
    return GuardJitEntry(state, [&]() -> CVar {
        if (!IsInterpClosure(cl) || !cl->func_ptr) {
            ThrowFakeluaException("attempt to call a non-function value");
        }
        return InterpreterExecute(state, AsInterpProto(cl->func_ptr), args, arg_num, cl);
    });
}

}// namespace fakelua
