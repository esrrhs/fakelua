#pragma once

#include "compile/compiler.h"
#include "fakelua.h"
#include "interp/interpreter.h"
#include "jit/vm.h"
#include "state/const_string.h"
#include "state/heap.h"
#include "util/logging.h"

#include <cstddef>
#include <memory>
#include <string>
#include <type_traits>
#include <typeindex>
#include <unordered_map>
#include <vector>

struct TCCState;

namespace fakelua {

// 与生成 C 里的 FlLuaFnMap 同布局。dispatcher 仅标记数值特化函数的入口分发器。
struct FlLuaFnMap {
    const void *addr;
    const char *lua_name;
    int line;
    int dispatcher;
};

namespace native {
class IoContext;
}

// JIT 错误边界，完整定义在 jit/jit_error_boundary.h
struct JitErrorBoundary;

// 生成代码写入的「当前 Lua 源码位置」。字段顺序与类型必须和 c_runtime_header.h 里的
// FlLuaLoc 一致（生成代码直接按这个布局读写 State 上的实例）。
struct LuaLoc {
    const char *file = nullptr;
    int line = 0;
};

static_assert(std::is_standard_layout_v<LuaLoc>);
static_assert(offsetof(LuaLoc, line) == sizeof(const char *));

// 一条 Lua 调用帧。前两个字段与 LuaLoc / 生成代码里的 FlLuaLoc 对齐，这样
// FL_LOC_SET 写到栈顶帧时只覆盖 file/line，不会碰到函数名。
// func 指向稳定存储（生成代码里的字符串字面量，或 FuncProto::name）。
struct LuaFrame {
    const char *file = nullptr;
    int line = 0;
    const char *func = nullptr;
};

static_assert(std::is_standard_layout_v<LuaFrame>);
static_assert(offsetof(LuaFrame, line) == sizeof(const char *));
static_assert(offsetof(LuaFrame, func) == sizeof(const char *) + alignof(const char *));

inline constexpr int kMaxLuaStack = 256;

// 单个运行实例
// 线程模型：State 是单线程实体，由调用方保证同一时刻只有一个线程访问它。
// 本类所有成员（包括 reentrant_count_ 的 Add/Sub、heap_、vm_ 等）都未加锁：
//  - reentrant_count_ 只在脚本执行入口/出口处自增自减，用来检测重入而非跨线程计数；
//  - heap_ / vm_ / const_string_ 也依赖调用方的线程亲和性。
// 如果将来需要跨线程共享同一 State，需要在此处引入同步或改为每线程一份 State。
class State {
public:
    explicit State(const StateConfig &config = {});
    ~State();

    void Reset() {
        DEBUG_ASSERT(reentrant_count_ == 0);
        heap_.Reset();
        interp_state_.Reset();
        for (auto &loc: active_lua_locs_) {
            loc = LuaLoc{};
        }
        lua_depth_ = 0;
        lua_frames_[kMaxLuaStack] = LuaFrame{};
        ClearSpecThrow();
        ++arena_epoch_;
        // 函数地址表跟着已加载的 JIT 镜像走，由镜像卸载时按 owner 清理；顶层 Call 的 Reset 不能清空。
    }

    [[nodiscard]] uint64_t ArenaEpoch() const {
        return arena_epoch_;
    }

    void RetainJitHandle(JITHandlePtr handle) {
        if (!handle) {
            return;
        }
        for (const auto &existing: retained_jit_handles_) {
            if (existing == handle) {
                return;
            }
        }
        retained_jit_handles_.push_back(std::move(handle));
    }

    [[nodiscard]] bool InActiveDispatch() const {
        return active_dispatch_depth_ > 0;
    }

    void DeferJitHandleUnload(JITHandlePtr handle) {
        if (handle) {
            deferred_unload_handles_.push_back(std::move(handle));
        }
    }

    uint64_t NextAnonFnSeq() {
        return ++next_anon_fn_seq_;
    }

    struct ActiveDispatchScope {
        explicit ActiveDispatchScope(State *s) : s_(s) {
            if (s_) {
                ++s_->active_dispatch_depth_;
            }
        }
        ~ActiveDispatchScope() {
            if (s_ && --s_->active_dispatch_depth_ == 0 && !s_->deferred_unload_handles_.empty()) {
                auto to_release = std::move(s_->deferred_unload_handles_);
                s_->deferred_unload_handles_.clear();
            }
        }
        ActiveDispatchScope(const ActiveDispatchScope &) = delete;
        ActiveDispatchScope &operator=(const ActiveDispatchScope &) = delete;

    private:
        State *s_;
    };

    [[nodiscard]] const StateConfig &GetStateConfig() const {
        return config_;
    }

    Compiler &GetCompiler() {
        return compiler_;
    }

    Heap &GetHeap() {
        return heap_;
    }

    ConstString &GetConstString() {
        return const_string_;
    }

    Vm &GetVM() {
        return vm_;
    }

    InterpState &GetInterpState() {
        return interp_state_;
    }

    [[nodiscard]] int GetReentrantCount() const {
        return reentrant_count_;
    }

    // 单线程调用（见类注释），无需原子操作。
    void AddReentrantCount() {
        ++reentrant_count_;
    }

    // 单线程调用（见类注释），无需原子操作。
    void SubReentrantCount() {
        --reentrant_count_;
    }

    void SetVarInterfaceNewFunc(const std::function<VarInterface *()> &func) {
        DEBUG_ASSERT(func != nullptr);
        var_interface_new_func_ = func;
    }

    std::function<VarInterface *()> &GetVarInterfaceNewFunc() {
        return var_interface_new_func_;
    }

    // native 模块（net、mysql、redis、http）共用的 libevent 循环。按需创建。
    native::IoContext &GetIoContext();

    // 外部模块动态库在注册时登记的 State 清理回调（模块的 OnStateDeleted）：
    // FakeluaDeleteState 在 delete 前依次调用，与静态模块的清理同路。
    void AddStateCleanupCallback(std::function<void(State *)> cb) {
        state_cleanup_callbacks_.push_back(std::move(cb));
    }
    void RunStateCleanupCallbacks() {
        for (auto &cb : state_cleanup_callbacks_) {
            if (cb) cb(this);
        }
        state_cleanup_callbacks_.clear();
    }

    // 本 State 的原生对象管理器。它是 State 的一部分，不存在游离的实例（构造函数私有，
    // 只有 State 能建）：对象、分组、全局对象、id 发号都不跨 State 共享。
    NativeObjectManager &GetNativeObjectManager() {
        return native_objects_;
    }

    // JIT 错误边界链的栈顶，为空表示当前不在 JIT 代码执行过程中。
    // 边界本身在 C++ 栈上，这里只存链顶指针，由 JitErrorBoundaryScope 维护。
    [[nodiscard]] JitErrorBoundary *GetJitErrorBoundary() const {
        return jit_error_boundary_;
    }

    void SetJitErrorBoundary(JitErrorBoundary *boundary) {
        jit_error_boundary_ = boundary;
    }

    // JIT 生成代码在编译加载完成（__fakelua_init）时把本文件级的全局位置变量地址传给宿主 State。
    // 动态库运行期只修改自己的全局变量，抛异常时宿主层直接通过该变量地址读取文件与行号。
    void RegisterLuaLoc(JITType jit_type, LuaLoc *loc) {
        if (!loc) {
            return;
        }
        const auto idx = static_cast<size_t>(jit_type);
        if (idx < JIT_MAX) {
            for (auto *existing: lua_locs_[idx]) {
                if (existing == loc) {
                    return;
                }
            }
            lua_locs_[idx].push_back(loc);
        }
    }

    void UnregisterLuaLoc(JITType jit_type, LuaLoc *loc) {
        if (!loc) {
            return;
        }
        if (jit_type == JIT_GCC || jit_type == JIT_LLVM) {
            std::erase_if(jit_fn_symbols_, [loc](const auto &kv) { return kv.second.owner == loc; });
        }
        const auto idx = static_cast<size_t>(jit_type);
        if (idx < JIT_MAX) {
            auto &vec = lua_locs_[idx];
            for (auto it = vec.begin(); it != vec.end(); ++it) {
                if (*it == loc) {
                    vec.erase(it);
                    return;
                }
            }
        }
    }

    [[nodiscard]] const std::vector<LuaLoc *> &GetLuaLocs(JITType jit_type) const {
        const auto idx = static_cast<size_t>(jit_type);
        return lua_locs_[idx < JIT_MAX ? idx : 0];
    }

    // 单槽活动源码位置：所有编译单元通过 __fakelua_bind 绑定的指针直接写入对应引擎的槽位，
    // LuaLocScope 只需按值保存/恢复这一份 16 字节结构体，无需堆分配或 O(N^2) 遍历全部单元。
    [[nodiscard]] LuaLoc &GetActiveLuaLoc(JITType jit_type) {
        const auto idx = static_cast<size_t>(jit_type);
        return active_lua_locs_[idx < JIT_MAX ? idx : 0];
    }

    [[nodiscard]] const LuaLoc &GetActiveLuaLoc(JITType jit_type) const {
        const auto idx = static_cast<size_t>(jit_type);
        return active_lua_locs_[idx < JIT_MAX ? idx : 0];
    }

    // Lua 调用栈。TCC 经 __fakelua_bind 拿到 frames/depth 指针直接写，解释器走 Push/Pop；
    // GCC 不在热路径写帧，出错时由栈展开和符号表拼回。
    // 槽位 0..kMaxLuaStack-1 固定保存前 kMaxLuaStack 层，不因更深递归回绕覆盖；
    // 槽位 kMaxLuaStack 保存超出上限时的当前最内层帧。
    [[nodiscard]] LuaFrame *LuaFrames() {
        return lua_frames_;
    }

    [[nodiscard]] int *LuaDepthPtr() {
        return &lua_depth_;
    }

    [[nodiscard]] int LuaDepth() const {
        return lua_depth_;
    }

    [[nodiscard]] const LuaFrame &OverflowLuaFrame() const {
        return lua_frames_[kMaxLuaStack];
    }

    void RestoreLuaStack(int depth, const LuaFrame &overflow) {
        lua_depth_ = depth > 0 ? depth : 0;
        lua_frames_[kMaxLuaStack] = overflow;
    }

    void PushLuaFrame(const char *func, const char *file, int line, LuaFrame *saved_overflow = nullptr);
    void PopLuaFrame(const LuaFrame *saved_overflow = nullptr);
    // 尾调用替换栈顶，不增加深度。
    void RetargetTopLuaFrame(const char *func, const char *file);
    void SetTopLuaLine(int line);

    [[nodiscard]] const LuaFrame *TopLuaFrame() const {
        if (lua_depth_ <= 0) {
            return nullptr;
        }
        const int idx = (lua_depth_ - 1) < kMaxLuaStack ? (lua_depth_ - 1) : kMaxLuaStack;
        return &lua_frames_[idx];
    }

    // 最近调用在前。没有帧时返回空串。
    [[nodiscard]] std::string FormatLuaStack() const;
    // 一次扫栈同时产出出错位置（file:line）与 Lua 调用栈文本，避免报错路径重复展开。
    void CaptureLuaError(std::string &loc, std::string &lua_stack) const;
    // 只在抛错分支上调用。name 是字符串字面量，file 指向已加载的文件名。
    void NoteSpecThrow(const char *name, const char *file, int line) {
        spec_throw_hint_name_ = name;
        spec_throw_hint_file_ = file;
        spec_throw_hint_line_ = line;
    }
    void ClearSpecThrow() {
        spec_throw_hint_name_ = nullptr;
        spec_throw_hint_file_ = nullptr;
        spec_throw_hint_line_ = 0;
    }

    struct JitFnSymbol {
        const void *owner = nullptr;
        std::string lua_name;
        std::string file;
        int line = 0;
        bool dispatcher = false;
    };
    void RegisterJitFn(const void *owner, const void *addr, const char *lua_name, const char *file, int line, bool dispatcher);

    [[nodiscard]] FlHeapSlot &GetTempHeapSlot() {
        return temp_heap_slot_;
    }

    [[nodiscard]] FlHeapSlot &GetConstHeapSlot() {
        return const_heap_slot_;
    }

    // __fakelua_init（解释器与 JIT）期间为 true：Lua 值分配走常量堆，帧 Reset 后仍然有效。
    void SetInterpConstAlloc(bool v) {
        interp_const_alloc_ = v;
    }

    [[nodiscard]] bool InterpConstAlloc() const {
        return interp_const_alloc_;
    }

    [[nodiscard]] const bool *InterpConstAllocPtr() const {
        return &interp_const_alloc_;
    }

    // 分配会跨帧存活的 Lua 值（表、字符串、闭包等）。init 期间切到常量堆。
    HeapAllocator &GetValueAllocator() {
        return heap_.GetAllocator(interp_const_alloc_);
    }

    struct ConstAllocScope {
        explicit ConstAllocScope(State *s) : s_(s), prev_(s->InterpConstAlloc()) {
            s_->SetInterpConstAlloc(true);
        }

        ~ConstAllocScope() {
            s_->SetInterpConstAlloc(prev_);
        }

        ConstAllocScope(const ConstAllocScope &) = delete;
        ConstAllocScope &operator=(const ConstAllocScope &) = delete;

    private:
        State *s_;
        bool prev_;
    };

    // 当前正在执行的脚本引擎（TCC/GCC/解释器）。
    // 每次 C++ 原生函数被 Lua 调起（FakeluaCallByName/CallByNameArgs 的汇聚点）都会压入
    // 调用方引擎，嵌套调用（JIT → native → Lua 回调 → native）逐层保存恢复。
    // 用途：异步回调（mysql 等）在登记时记住"是从哪个引擎发起的"，结果回来后派回同一引擎，
    // 与旧的内联闭包自带 func_ptr 的语义一致；不能固定派发到 TCC。
    // 栈空（C++ 宿主不经 Lua 直接调原生内部 API）时返回 JIT_TCC，与历史行为一致。
    [[nodiscard]] JITType CurrentJit() const {
        return current_jit_;
    }

    // C 编译单元（TCC 生成的 C 代码）不能用 C++ 的 JitContextScope，由 extern "C"
    // 的 FakeluaJitContextPush/Pop 经这对 getter/setter 维护当前引擎。
    void SetCurrentJit(JITType jit) {
        current_jit_ = jit;
    }

    struct JitContextScope {
        explicit JitContextScope(State *s, JITType jit) : s_(s), prev_(s->current_jit_) {
            s_->current_jit_ = jit;
        }

        ~JitContextScope() {
            s_->current_jit_ = prev_;
        }

        JitContextScope(const JitContextScope &) = delete;
        JitContextScope &operator=(const JitContextScope &) = delete;

    private:
        State *s_;
        JITType prev_;
    };

    // 本 State 的日志输出目标。为 nullptr 表示没指定日志文件，只打控制台。
    LogSink *GetLogSink() const {
        return log_sink_.get();
    }

    [[nodiscard]] LogLevel GetLogLevel() const {
        return log_level_;
    }

    void SetLogLevel(LogLevel level) {
        log_level_ = level;
    }

    void SetLogFile(const std::string &path, size_t max_size = 10 * 1024 * 1024, size_t max_files = 5);

    // 进程/宿主传入的程序启动参数（不含 argv[0] 与脚本路径）。
    // flua 宿主：gflags 解析后 argv[2..]；AOT 可执行文件：argv[1..]。
    // Lua 侧经 os.argc() / os.argv(i) / os.args() 读取，不走环境变量。
    void SetProgramArgs(std::vector<std::string> args) {
        program_args_ = std::move(args);
    }
    [[nodiscard]] const std::vector<std::string> &GetProgramArgs() const {
        return program_args_;
    }

    // 某个 native 模块在本 State 上的私有状态，首次访问时创建，随 State 销毁。
    // 以前各模块把它存在自己文件里的 static unordered_map<State *, X> 中，那是全进程
    // 一份：两个线程各跑自己的 State（见上面的线程模型），同时创建对象就会并发改同一个
    // map，一边 rehash 一边 find 是未定义行为。挪到 State 上之后没有共享容器，也就不需
    // 要加锁。
    // 类型本身就是键，所以每个模块必须用自己专属的类型，不能直接拿 std::vector 这类
    // 通用类型当状态，否则两个模块会撞进同一个槽。
    template<typename T>
    T &GetModuleState() {
        const auto key = std::type_index(typeid(T));
        auto it = module_states_.find(key);
        if (it == module_states_.end()) {
            ModuleStateHolder holder(new T(), [](void *p) { delete static_cast<T *>(p); });
            it = module_states_.emplace(key, std::move(holder)).first;
        }
        return *static_cast<T *>(it->second.get());
    }

    // 只查不建，没有则返回 nullptr。清理路径上用这个：那时再创建一个空状态没有意义，而
    // FakeluaDeleteState 会无条件调用每个模块的清理，用上面那个会给每个 State 白建一堆
    // 从没用过的模块状态。
    template<typename T>
    T *TryGetModuleState() {
        const auto it = module_states_.find(std::type_index(typeid(T)));
        return it == module_states_.end() ? nullptr : static_cast<T *>(it->second.get());
    }

private:
    // 类型擦除的持有者：State 不认识各模块的状态类型，靠这个函数指针在销毁时按真实
    // 类型析构。
    using ModuleStateHolder = std::unique_ptr<void, void (*)(void *)>;

    // 声明在最前：销毁是声明的逆序，所以它最后才析构 —— 其他成员析构的时候还可能打日志
    // （比如原生对象的 finalizer）。用函数指针删除器是为了不必在这里看到 LogSink 的定义。
    std::unique_ptr<LogSink, void (*)(LogSink *)> log_sink_{nullptr, nullptr};
    LogLevel log_level_ = LogLevel::Info;

    std::function<VarInterface *()> var_interface_new_func_;
    JitErrorBoundary *jit_error_boundary_ = nullptr;
    LuaLoc active_lua_locs_[JIT_MAX]{};
    std::vector<LuaLoc *> lua_locs_[JIT_MAX];
    struct MergedLuaFrame {
        const char *file = nullptr;
        int line = 0;
        const char *func = nullptr;
    };
    void CollectMergedLuaFrames(std::vector<MergedLuaFrame> &out, int &omitted_count, int &omitted_pos) const;
    [[nodiscard]] std::string FormatMergedLuaFrames(const std::vector<MergedLuaFrame> &frames, int omitted_count, int omitted_pos) const;

    LuaFrame lua_frames_[kMaxLuaStack + 1]{};
    int lua_depth_ = 0;
    const char *spec_throw_hint_name_ = nullptr;
    const char *spec_throw_hint_file_ = nullptr;
    int spec_throw_hint_line_ = 0;
    std::unordered_map<const void *, JitFnSymbol> jit_fn_symbols_;
    FlHeapSlot temp_heap_slot_;
    FlHeapSlot const_heap_slot_;
    bool interp_const_alloc_ = false;
    uint64_t arena_epoch_ = 1;
    // 当前执行引擎，初值 TCC（无 Lua 调用栈的边界场景，与 kNativeCallbackJit 一致）。
    JITType current_jit_ = JIT_TCC;
    int reentrant_count_ = 0;
    StateConfig config_;
    std::vector<std::string> program_args_;
    Compiler compiler_;
    Heap heap_;
    ConstString const_string_;
    Vm vm_{this};
    std::vector<JITHandlePtr> retained_jit_handles_;
    std::vector<JITHandlePtr> deferred_unload_handles_;
    int active_dispatch_depth_ = 0;
    uint64_t next_anon_fn_seq_ = 0;
    InterpState interp_state_;

    // 下面三个的声明顺序是有讲究的：销毁是声明的逆序，而它们之间有依赖，写反会在
    // ~State 里踩到已经析构的成员。
    // 依赖关系（销毁的先后）：
    //  1. native_objects_ 最先销毁。它的 Clear() 会回调进各模块（如 io）去清掉指向这些
    //     对象的缓存，所以那时 module_states_ 必须还在。
    //  2. module_states_ 次之。里面只是一堆 NativeObject 裸指针，析构时不会去碰对象本身。
    //  3. io_context_ 最后。原生对象的 finalizer 要停 socket、关连接，那些都跑在它上面。
    // 常规路径上其实轮不到这里：FakeluaDeleteState 会在 delete state 之前显式做完各模块
    // 的清理。这个顺序是给直接 new/delete State 的用法兜底的。
    std::unique_ptr<native::IoContext> io_context_;
    std::vector<std::function<void(State *)>> state_cleanup_callbacks_;
    std::unordered_map<std::type_index, ModuleStateHolder> module_states_;
    NativeObjectManager native_objects_{this};
};

}// namespace fakelua
