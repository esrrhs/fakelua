#pragma once

#include "fakelua.h"
#include "jit/vm_function.h"
#include "var/var.h"
#include <atomic>
#include <functional>
#include <string_view>

namespace fakelua {

// 虚拟机：负责运行时函数注册与查找
// 线程模型：整个 fakelua 运行时假定单线程使用——一个 State 同一时刻只会被一个线程持有，
// 注册/查找 VmFunction、分配全局名都发生在编译或初始化阶段，不会与执行期读者并发。
// 因此本类所有成员（vm_functions_ 的 find+emplace、global_name_ 的自增）都没有加锁。
// 若将来需要支持多线程共享同一 State，需要在此处补同步；否则请保持调用侧线程亲和性。
// C++ 原生函数回调：接收当前 State*、参数数组和参数个数，返回 CVar
using NativeFuncCallback = std::function<CVar(State *, CVar *, int)>;

// 原生函数注册条目
struct NativeFuncEntry {
    int arg_count = 0;
    bool is_vararg = false;
    NativeFuncCallback callback;
};

class Vm {
public:
    explicit Vm(State *owner = nullptr) : owner_(owner) {}

    // 注册 JIT 编译的 fakelua 函数（单线程调用，见类注释）
    void RegisterFunction(const VmFunction &func);

    // 将包含指定函数代码地址的 JIT 产物句柄钉死在所属 State 上（冷路径：闭包跨帧提升时调用）
    void RetainHandleForCodeAddr(const void *func_ptr);

    // 获取 JIT 函数（拷贝 VmFunction，含 name 与各后端 handle 的 shared_ptr）
    [[nodiscard]] VmFunction GetFunction(std::string_view name) const {
        if (const auto *fn = FindFunction(name)) {
            return *fn;
        }
        return {};
    }

    // 热路径查找：返回表内指针，避免每次调用拷贝 VmFunction。
    // 指针在下一次 RegisterFunction 触发 rehash 前有效；调用前先取出 addr / 签名。
    [[nodiscard]] const VmFunction *FindFunction(std::string_view name) const {
        if (const auto iter = vm_functions_.find(name); iter != vm_functions_.end()) {
            return &iter->second;
        }
        return nullptr;
    }

    // 注册 C++ 原生函数（可在编译前或编译后调用）
    // 注册后可在 lua 脚本中直接以函数名调用，通过 FakeluaCallByName 分发
    void RegisterNativeFunction(const std::string &name, int arg_count, bool is_vararg, NativeFuncCallback callback) {
        native_functions_[name] = NativeFuncEntry{arg_count, is_vararg, std::move(callback)};
        version_ = NextVersion();
    }

    [[nodiscard]] const uint64_t *VersionPtr() const {
        return &version_;
    }

    [[nodiscard]] uint64_t Version() const {
        return version_;
    }

    // 导出当前已注册的原生函数名与模块根名（供自举编译器 --symbols / --worker 语义检查）
    [[nodiscard]] std::string ExportNativeSymbolsText() const {
        std::string out;
        out.reserve(native_functions_.size() * 24);
        std::unordered_map<std::string_view, bool> roots;
        for (const auto &[name, entry]: native_functions_) {
            (void) entry;
            out += "func ";
            out += name;
            out.push_back('\n');
            if (const size_t dot = name.find('.'); dot != std::string::npos && dot > 0) {
                const std::string_view root(name.data(), dot);
                if (roots.emplace(root, true).second) {
                    out += "root ";
                    out.append(root.data(), root.size());
                    out.push_back('\n');
                }
            }
        }
        return out;
    }

    // 查找原生函数条目（供 FakeluaCallByName 分发用）
    [[nodiscard]] const NativeFuncEntry *FindNativeFunction(std::string_view name) const {
        const auto it = native_functions_.find(name);
        return it != native_functions_.end() ? &it->second : nullptr;
    }

    // 是否存在以 prefix 开头的注册原生函数名（语义分析用它识别 math.xxx / string.xxx
    // 这类点号原生库的模块根名，模块名本身不是脚本变量）
    [[nodiscard]] bool HasNativeFunctionWithPrefix(std::string_view prefix) const {
        for (const auto &[name, entry]: native_functions_) {
            if (name.starts_with(prefix)) {
                return true;
            }
        }
        return false;
    }

    // 分配一个唯一的全局变量名
    std::string AllocGlobalName() {
        return std::format("__fakelua_global_{}__", global_name_++);
    }

private:
    // 透明哈希：FakeluaCallByName 热路径可用 string_view 查表，避免每次堆分配
    struct TransparentStringHash {
        using is_transparent = void;

        size_t operator()(std::string_view s) const noexcept {
            return std::hash<std::string_view>{}(s);
        }

        size_t operator()(const std::string &s) const noexcept {
            return std::hash<std::string_view>{}(s);
        }
    };

    struct TransparentStringEq {
        using is_transparent = void;

        bool operator()(std::string_view a, std::string_view b) const noexcept {
            return a == b;
        }
    };

    static uint64_t NextVersion() {
        static std::atomic<uint64_t> next_version{1};
        return next_version.fetch_add(1, std::memory_order_relaxed);
    }

    std::unordered_map<std::string, VmFunction, TransparentStringHash, TransparentStringEq> vm_functions_;
    std::unordered_map<std::string, NativeFuncEntry, TransparentStringHash, TransparentStringEq> native_functions_;
    State *owner_ = nullptr;
    uint64_t global_name_ = 0;
    uint64_t version_ = NextVersion();
};

struct FlCallCache;

extern "C" void *FakeluaAlloc(State *state, size_t size, bool is_const);

extern "C" void FakeluaThrowError(State *state, const char *msg);

extern "C" void FakeluaThrowSpec(State *state, const char *msg, const char *spec_name, const char *spec_file, int spec_line);

extern "C" CVar FakeluaCallByName(State *state, int jit_type, const char *name, int arg_num, ...);

extern "C" CVar FakeluaCallByNameCached(State *state, int jit_type, const char *name, FlCallCache *cache, int arg_num, ...);

extern "C" CVar FakeluaCallNativeCached(State *state, const void *native_entry_ptr, int arg_num, CVar *args);

extern "C" CVar FlEvalLoadClosure(State *state, VarClosure *cl, int arg_num, const CVar *args);

extern "C" CVar FakeluaAllocMultiCVar(State *state, int count);

extern "C" void FakeluaSetMultiCVarElement(CVar *multi, int idx, CVar val);

extern "C" int FakeluaJitContextPush(State *s, int jit);

extern "C" void FakeluaJitContextPop(State *s, int prev);

extern "C" CVar FakeluaPromoteConstBoxValue(State *state, CVar val);

CVar PromoteConstBoxValue(State *state, CVar val);

// 数组版 FakeluaCallByName，供解释器使用
CVar CallByNameArgs(State *state, int jit_type, std::string_view name, int arg_num, const CVar *args);

}// namespace fakelua
