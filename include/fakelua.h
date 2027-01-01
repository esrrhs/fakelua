#pragma once

#include <algorithm>
#include <cstdint>
#include <format>
#include <functional>
#include <memory>
#include <ranges>
#include <string>
#include <vector>
#include <type_traits>

namespace fakelua {

// 版本号定义（主版本.次版本.patch），_VERSION 字符串在此基础上生成
#define FAKELUA_VERSION_MAJOR 2
#define FAKELUA_VERSION_MINOR 1
#define FAKELUA_VERSION_PATCH 0
#define FAKELUA_VERSION_STRING "2.1.0"

constexpr size_t kMaxFunctionInputParams = 32;
constexpr size_t kMaxMathSpecializedParams = 8;

// 用于FakeLua与原生代码之间的通信，传输像table这样的复杂类型。
struct VarInterface {
    enum class Type {
        MIN,
        NIL = MIN,
        BOOL,
        INT,
        FLOAT,
        STRING,
        TABLE,
        MAX = TABLE,
    };

    virtual ~VarInterface() = default;

    [[nodiscard]] virtual Type ViGetType() const = 0;

    virtual void ViSetNil() = 0;

    virtual void ViSetBool(bool v) = 0;

    virtual void ViSetInt(int64_t v) = 0;

    virtual void ViSetFloat(double v) = 0;

    virtual void ViSetString(const std::string_view &v) = 0;

    virtual void ViSetTable(const std::vector<std::pair<VarInterface *, VarInterface *>> &kv) = 0;

    [[nodiscard]] virtual bool ViGetBool() const = 0;

    [[nodiscard]] virtual int64_t ViGetInt() const = 0;

    [[nodiscard]] virtual double ViGetFloat() const = 0;

    [[nodiscard]] virtual std::string_view ViGetString() const = 0;

    [[nodiscard]] virtual size_t ViGetTableSize() const = 0;

    [[nodiscard]] virtual std::pair<VarInterface *, VarInterface *> ViGetTableKv(int index) const = 0;

    [[nodiscard]] virtual std::string ViToString(int tab) const = 0;
};

// 简单的实现，仅用于测试和调试。实际使用中，用户可以根据需要实现自己的 VarInterface。
struct SimpleVarImpl final : public VarInterface {
    SimpleVarImpl() = default;

    ~SimpleVarImpl() override {
        ClearTable();
    }

    [[nodiscard]] Type ViGetType() const override {
        return type_;
    }

    void ClearTable() {
        if (type_ == Type::TABLE) {
            for (auto &[k, v]: table_) {
                delete k;
                delete v;
            }
            table_.clear();
        }
    }

    void ViSetNil() override {
        ClearTable();
        type_ = Type::NIL;
    }

    void ViSetBool(bool v) override {
        ClearTable();
        type_ = Type::BOOL;
        bool_ = v;
    }

    void ViSetInt(int64_t v) override {
        ClearTable();
        type_ = Type::INT;
        int_ = v;
    }

    void ViSetFloat(double v) override {
        ClearTable();
        type_ = Type::FLOAT;
        float_ = v;
    }

    void ViSetString(const std::string_view &v) override {
        ClearTable();
        type_ = Type::STRING;
        string_ = v;
    }

    void ViSetTable(const std::vector<std::pair<VarInterface *, VarInterface *>> &kv) override {
        ClearTable();
        type_ = Type::TABLE;
        table_.reserve(kv.size());
        for (const auto &[k, v]: kv) {
            table_.emplace_back(CloneFrom(k), CloneFrom(v));
        }
    }

private:
    // Deep-clone a VarInterface into a heap-allocated SimpleVarImpl.
    // SimpleVarImpl owns the returned pointer.
    static SimpleVarImpl *CloneFrom(VarInterface *src) {
        auto *dst = new SimpleVarImpl();
        if (!src) return dst;
        switch (src->ViGetType()) {
            case Type::NIL:
                break;// default is NIL
            case Type::BOOL:
                dst->ViSetBool(src->ViGetBool());
                break;
            case Type::INT:
                dst->ViSetInt(src->ViGetInt());
                break;
            case Type::FLOAT:
                dst->ViSetFloat(src->ViGetFloat());
                break;
            case Type::STRING:
                dst->ViSetString(src->ViGetString());
                break;
            case Type::TABLE: {
                std::vector<std::pair<VarInterface *, VarInterface *>> sub;
                sub.reserve(src->ViGetTableSize());
                for (size_t i = 0; i < src->ViGetTableSize(); ++i) {
                    auto [sk, sv] = src->ViGetTableKv(static_cast<int>(i));
                    sub.emplace_back(CloneFrom(sk), CloneFrom(sv));
                }
                // Directly assign the already-cloned sub-entries to avoid double clone.
                dst->type_ = Type::TABLE;
                dst->table_ = std::move(sub);
                break;
            }
        }
        return dst;
    }

public:
    [[nodiscard]] bool ViGetBool() const override {
        return bool_;
    }

    [[nodiscard]] int64_t ViGetInt() const override {
        return int_;
    }

    [[nodiscard]] double ViGetFloat() const override {
        return float_;
    }

    [[nodiscard]] std::string_view ViGetString() const override {
        return string_;
    }

    [[nodiscard]] size_t ViGetTableSize() const override {
        return table_.size();
    }

    [[nodiscard]] std::pair<VarInterface *, VarInterface *> ViGetTableKv(int index) const override {
        return table_[index];
    }

    [[nodiscard]] std::string ViToString(int tab) const override {
        std::string ret;
        switch (type_) {
            case Type::NIL:
                ret = "nil";
                break;
            case Type::BOOL:
                ret = bool_ ? "true" : "false";
                break;
            case Type::INT:
                ret = std::to_string(int_);
                break;
            case Type::FLOAT:
                ret = std::to_string(float_);
                break;
            case Type::STRING:
                ret = std::format("\"{}\"", string_);
                break;
            case Type::TABLE:
                ret = "table:";
                for (const auto &[fst, snd]: table_) {
                    ret += std::format("\n{}[{}] = {}", std::string(tab + 1, '\t'), fst->ViToString(tab + 1), snd->ViToString(tab + 1));
                }
                break;
        }

        return ret;
    }

    // 按键对表进行排序，仅用于调试
    void ViSortTable() {
        std::sort(table_.begin(), table_.end(), [](const auto &a, const auto &b) {
            if (a.first->ViGetType() != b.first->ViGetType()) {
                return a.first->ViGetType() < b.first->ViGetType();
            }
            switch (a.first->ViGetType()) {
                case Type::NIL:
                    return false;
                case Type::BOOL:
                    return a.first->ViGetBool() < b.first->ViGetBool();
                case Type::INT:
                    return a.first->ViGetInt() < b.first->ViGetInt();
                case Type::FLOAT:
                    return a.first->ViGetFloat() < b.first->ViGetFloat();
                case Type::STRING:
                    return a.first->ViGetString() < b.first->ViGetString();
                case Type::TABLE:
                    return a.first->ViGetTableSize() < b.first->ViGetTableSize();
                default:
                    return false;
            }
        });
        for (const auto &val: table_ | std::views::values) {
            if (val->ViGetType() == Type::TABLE) {
                dynamic_cast<SimpleVarImpl *>(val)->ViSortTable();
            }
        }
    }

    Type type_ = Type::NIL;
    bool bool_ = false;
    int64_t int_ = 0;
    double float_ = 0;
    std::string string_;
    std::vector<std::pair<VarInterface *, VarInterface *>> table_;
};

class VarTable;
class VarMulti;
class VarString;
class VarClosure;
class Var;

// 基本变量类型，包含类型标识 and 数据。数据使用 union 存储，根据类型标识来访问。
// 必须保持为 POD 类型，以确保 C JIT 代码 and C++ 宿主代码之间的 ABI 兼容性。
// 特别是 arm64 平台的非 POD 结构体返回值调用约定与 POD 不同。
struct CVar {
    int type_ = 0;
    int flag_ = 0;

    union cvar_data {
        bool b;
        int64_t i;
        double f;
        VarString *s;
        VarTable *t;
        VarMulti *m;
        VarClosure *cl;
    };

    cvar_data data_{};
};

// 确保 CVar 是标准布局类型（POD），以匹配 C 代码中的定义
static_assert(std::is_standard_layout_v<CVar>, "CVar must be standard-layout for ABI compatibility");
static_assert(std::is_trivially_copyable_v<CVar>, "CVar must be trivially copyable for ABI compatibility");

// VarClosure 完整定义在 var_closure.h 中（仅 .cpp 文件 include）
// 这里 forward-declare 供 CVar 联合体使用
// Call() 模板通过 inter::DispatchCall 间接使用 Multi，无需在此暴露 VarMulti 定义

// JIT类型
enum JITType {
    // TinyCC 是一个小型的 C 语言编译器，支持即时编译（JIT）。它的特点是编译速度快，适合于需要快速生成和执行代码的场景
    JIT_TCC = 0,
    // GCC 后端：将生成 C 代码通过系统 gcc 编译为动态库并加载执行
    JIT_GCC,
    // 字节码解释器：将 AST 编译为寄存器字节码后解释执行，无需 C 编译器
    JIT_INTERP,
    // 浏览器 WebAssembly 后端：生成的 C 由页面侧 clang.wasm 编译为独立 guest wasm
    // 镜像，经 flweb_attach_jit 注册到本槽位；宿主进程内没有对应的编译器后端。
    // 只能追加在 JIT_INTERP 之后：已生成的 guest C 与旧产物依赖 0/1/2 的编号稳定。
    JIT_WASM,
    // 可选的进程内 LLVM/Clang C JIT 后端（仅在 FAKELUA_ENABLE_LLVM=ON 时可用）
    JIT_LLVM,
    JIT_MAX,
};

// 遍历宿主机内可用的执行后端（跳过仅浏览器侧存在的 JIT_WASM）。新增宿主后端只要插在
// JIT_MAX 之前，for (AllJitTypes()) 会自动覆盖。
struct JitTypeSpan {
    JITType data[JIT_MAX]{};
    int size = 0;

    const JITType *begin() const {
        return data;
    }

    const JITType *end() const {
        return data + size;
    }
};

inline const char *JitTypeName(JITType t) {
    switch (t) {
        case JIT_TCC:
            return "TCC";
        case JIT_GCC:
            return "GCC";
        case JIT_INTERP:
            return "INTERP";
        case JIT_WASM:
            return "WASM";
        case JIT_LLVM:
            return "LLVM";
        default:
            return "UNKNOWN";
    }
}

// TCC 代码页没有 DWARF 展开表，C++ 异常无法穿过 JIT 帧。
inline bool JitSupportsCppExceptions(JITType t) noexcept {
    return t != JIT_TCC;
}

// 宿主机内带编译器的后端。JIT_WASM 的 guest C 由页面侧 clang.wasm 在宿主之外编译后
// 经 flweb_attach_jit 注册，宿主没有产出它的编译器；JIT_LLVM 仅在开启 FAKELUA_ENABLE_LLVM
// 时存在。遍历宿主后端时跳过未启用的槽位。
inline bool JitHostBackend(JITType t) noexcept {
#if defined(FAKELUA_ENABLE_LLVM)
    return t != JIT_WASM;
#else
    return t != JIT_WASM && t != JIT_LLVM;
#endif
}

// 会生成 C 代码的后端（解释器没有 typed int/float 特化）。
inline bool JitEmitsCCode(JITType t) noexcept {
    return t == JIT_TCC || t == JIT_GCC || (t == JIT_LLVM && JitHostBackend(t));
}

inline JitTypeSpan AllJitTypes() {
    JitTypeSpan span;
    for (int i = 0; i < JIT_MAX; ++i) {
        const auto t = static_cast<JITType>(i);
        if (!JitHostBackend(t)) {
            continue;
        }
        span.data[span.size++] = t;
    }
    return span;
}

inline JitTypeSpan ExceptionJitTypes() {
    JitTypeSpan span;
    for (int i = 0; i < JIT_MAX; ++i) {
        const auto t = static_cast<JITType>(i);
        if (JitSupportsCppExceptions(t) && JitHostBackend(t)) {
            span.data[span.size++] = t;
        }
    }
    return span;
}

inline JitTypeSpan CCodeJitTypes() {
    JitTypeSpan span;
    for (int i = 0; i < JIT_MAX; ++i) {
        const auto t = static_cast<JITType>(i);
        if (JitEmitsCCode(t)) {
            span.data[span.size++] = t;
        }
    }
    return span;
}

// 语言 profile。Default 保持宿主 JIT 和浮点。Kernel 只在编译期拒绝浮点字面量和 `/`，
// 不改 CVar、运行时头文件，也不把 C 后端变成裸机后端。
enum class CompileMode {
    Default = 0,
    Kernel,
};

// 控制编译器的配置项
struct CompileConfig {
    // 跳过 JIT 编译。仅进行词法分析和语法解析。
    bool skip_jit = false;
    // 调试模式。如果为 true，JIT 代码将被转储到文件中。
    bool debug_mode = true;
    // 是否使用 JIT 编译，默认都开启
    bool disable_jit[JIT_MAX] = {false};
    // 记录生成的 C 代码（全局变量、函数声明、函数实现，不含公共头部）。
    // 开启后可通过 GetLastRecordedCCode(State*) 获取最近一次编译产生的代码片段。
    bool record_c_code = false;
    // AOT 模式：生成 C 代码但不执行任何 JIT，并在翻译单元末尾输出
    // __fakelua_aot_manifest 函数清单，供链接成独立可执行文件的胶水代码注册函数。
    // 完整翻译单元（含公共头部）通过 GetLastGeneratedCCode(State*) 获取。
    bool aot_mode = false;
    // 多文件 AOT 时的导出符号前缀（如 "u0_"）；单文件留空即保持无前缀。
    std::string aot_symbol_prefix;
    // 生成的 C 代码是否输出 `#line` 预处理指令（默认 true；关闭后配合 freestanding 组装可产出零 `#` 指令的纯 C99）。
    bool emit_line_directives = true;
    // flua 的 `--mode=kernel` 对应 CompileMode::Kernel。默认值不要改成 Kernel。
    CompileMode mode = CompileMode::Default;
};

inline void DisableAllJit(CompileConfig &cfg) {
    for (int i = 0; i < JIT_MAX; ++i) {
        cfg.disable_jit[i] = true;
    }
}

// 日志级别：低于它的日志不会输出。宿主用这个名字，不用记 0..6 的魔法数字。
enum class LogLevel : int {
    Trace = 0,
    Debug = 1,
    Info = 2,
    Warn = 3,
    Error = 4,
    Critical = 5,
    Off = 6,
};

struct StateTCCConfig {
    std::vector<std::string> include_paths = {"./include"};
    std::vector<std::string> library_paths = {"./lib"};
    std::vector<std::string> libraries;
};

struct StateGCCConfig {
    std::vector<std::string> include_paths;
    std::vector<std::string> library_paths;
    std::vector<std::string> libraries;
    // Best-effort persistent shared-library cache. Empty directory uses the
    // system-temp/fakelua/cache (POSIX: /uid-<uid>), not a home cache.
    // System cleanup is policy-dependent. Custom include/library configs bypass it.
    bool enable_cache = true;
    std::string cache_directory;
    // Maximum complete entries per directory, evicted in publication order (FIFO).
    // Zero means unlimited; enable_cache=false disables caching entirely.
    size_t cache_max_entries = 256;
};

struct StateConfig {
    // tcc编译配置
    StateTCCConfig tcc_config;
    // gcc编译配置
    StateGCCConfig gcc_config;

    // 本 State 的日志文件。留空则只打控制台，不写文件。运行期也可用 log.set_file 改。
    std::string log_file;
    // 日志文件的轮转参数，仅在 log_file 非空时生效
    size_t log_max_size = 10 * 1024 * 1024;
    size_t log_max_files = 5;
    // 本 State 的最低日志级别。常驻服务建议调到 Warn 以上，否则每次编译都会打 INFO 日志。
    LogLevel log_level = LogLevel::Info;

    // 外部模块动态库的搜索目录（默认动态模式：Boost/libevent 等模块在 libfakelua_*.so 里）：
    // 按此顺序查找 libfakelua_<模块>.so/.dylib/.dll，之后依次尝试环境变量 FAKELUA_MODULE_PATH
    // （分隔符 ':'，Windows ';'）、可执行文件所在目录及其 lib/ 与 ../lib 子目录。
    std::vector<std::string> external_module_dirs;
    // 只加载名单内模块（空 = 加载全部已启用的外部模块），元素为模块名如 "json"。
    std::vector<std::string> external_modules;
    // true 时任一已启用的外部模块找不到动态库或注册入口即抛异常；
    // 默认 false：只告警并跳过（用不到该模块的脚本仍可正常运行）。
    bool strict_external_modules = false;
};

class State;

// 创建 FakeLua 状态
State *FakeluaNewState(const StateConfig &cfg = {});

// 释放 FakeLua 状态
void FakeluaDeleteState(State *s);

// 加载本 State 的外部模块动态库（State 构造时已按 StateConfig 自动尝试一次，
// 本函数供构造后追加目录或显式重试，幂等）。返回 true 表示已启用的外部模块
// 全部加载完成；未启用动态外部模块的构建恒为 true。
bool FakeluaLoadExternalModules(State *s);

// RAII 守卫：在作用域内自动管理 State 的创建与销毁
class FakeluaStateGuard {
public:
    explicit FakeluaStateGuard(const StateConfig &cfg = {}) : state_(FakeluaNewState(cfg)) {
    }

    ~FakeluaStateGuard() {
        if (state_ != nullptr) {
            FakeluaDeleteState(state_);
        }
    }

    // 独占所有权语义：不允许拷贝，避免同一个 State 被 double-free。
    FakeluaStateGuard(const FakeluaStateGuard &) = delete;
    FakeluaStateGuard &operator=(const FakeluaStateGuard &) = delete;

    // 允许移动：移动后源对象不再持有 state，析构时不会重复释放。
    FakeluaStateGuard(FakeluaStateGuard &&other) noexcept : state_(other.state_) {
        other.state_ = nullptr;
    }

    FakeluaStateGuard &operator=(FakeluaStateGuard &&other) noexcept {
        if (this != &other) {
            if (state_ != nullptr) {
                FakeluaDeleteState(state_);
            }
            state_ = other.state_;
            other.state_ = nullptr;
        }
        return *this;
    }

    [[nodiscard]] State *GetState() const {
        return state_;
    }

private:
    State *state_;
};

// 编译文件
void CompileFile(State *s, const std::string &filename, const CompileConfig &cfg);

// 编译字符串
void CompileString(State *s, const std::string &str, const CompileConfig &cfg);

// 获取最近一次编译时记录的 C 代码（仅在 CompileConfig::record_c_code 为 true 时有效）。
// 返回全局变量、函数声明和函数实现部分，不含公共头部。
std::string GetLastRecordedCCode(State *s);

// 获取最近一次编译的完整 C 翻译单元（含公共运行时头与 AOT 函数清单），
// 仅在 CompileConfig::aot_mode 为 true 时有效。供 flua --aot 链接独立可执行文件用。
std::string GetLastGeneratedCCode(State *s);

// 调用某个脚本函数（定义在文件末尾）
template<typename Ret, typename... Args>
void Call(State *s, JITType type, const std::string_view &name, Ret &&ret, Args &&...args);

// 设置 VarInterface 构造实例函数
void SetVarInterfaceNewFunc(State *s, const std::function<VarInterface *()> &func);

// 获取 VarInterface 构造实例函数
std::function<VarInterface *()> &GetVarInterfaceNewFunc(State *s);

// 设置本 State 的调试日志级别。整数重载保留给按数字配置的地方（Lua 侧的 log.set_level），
// 宿主代码用 LogLevel 那个。
void SetDebugLogLevel(State *s, int level);
void SetDebugLogLevel(State *s, LogLevel level);

// 程序启动参数（不含 argv[0] / 脚本路径）。flua 宿主写入 gflags 之后的 argv[2..]；
// AOT 胶水写入 argv[1..]。Lua 侧经 os.argc()/os.argv(i)/os.args() 读取。
void SetProgramArgs(State *s, std::vector<std::string> args);
const std::vector<std::string> &GetProgramArgs(State *s);

class NativeObject;

namespace inter {

// 原生转 FakeLua
CVar NativeToFakeluaNil(State *s);
CVar NativeToFakeluaBool(State *s, bool v);
CVar NativeToFakeluaChar(State *s, char v);
CVar NativeToFakeluaUchar(State *s, unsigned char v);
CVar NativeToFakeluaShort(State *s, short v);
CVar NativeToFakeluaUshort(State *s, unsigned short v);
CVar NativeToFakeluaInt(State *s, long long v);
CVar NativeToFakeluaUint(State *s, unsigned int v);
CVar NativeToFakeluaLong(State *s, long v);
CVar NativeToFakeluaUlong(State *s, unsigned long v);
CVar NativeToFakeluaLonglong(State *s, long long v);
CVar NativeToFakeluaUlonglong(State *s, unsigned long long v);
CVar NativeToFakeluaFloat(State *s, double v);
CVar NativeToFakeluaDouble(State *s, double v);
CVar NativeToFakeluaCstr(State *s, const char *v);
CVar NativeToFakeluaStr(State *s, char *v);
CVar NativeToFakeluaString(State *s, const std::string &v);
CVar NativeToFakeluaStringView(State *s, const std::string_view &v);
void ThrowIfMultiCVar(const CVar &v);

CVar NativeToFakeluaVarInterface(State *s, VarInterface *v);
CVar NativeToFakeluaNativeObject(State *s, const NativeObject *obj);

template<typename T>
CVar NativeToFakelua(State *s, T v) {
    if constexpr (std::is_same_v<T, std::nullptr_t>) {
        return NativeToFakeluaNil(s);
    } else if constexpr (std::is_same_v<T, bool>) {
        return NativeToFakeluaBool(s, v);
    } else if constexpr (std::is_integral_v<T>) {
        // 整数类型统一通过 int64_t 存储；大于 32 位的类型走 Longlong 避免截断。
        if constexpr (sizeof(T) > sizeof(int)) {
            return NativeToFakeluaLonglong(s, static_cast<long long>(v));
        } else {
            return NativeToFakeluaInt(s, static_cast<int>(v));
        }
    } else if constexpr (std::is_floating_point_v<T>) {
        return NativeToFakeluaDouble(s, static_cast<double>(v));
    } else if constexpr (std::is_same_v<T, const char *>) {
        return NativeToFakeluaCstr(s, v);
    } else if constexpr (std::is_same_v<T, char *>) {
        return NativeToFakeluaStr(s, v);
    } else if constexpr (std::is_same_v<T, std::string>) {
        return NativeToFakeluaString(s, v);
    } else if constexpr (std::is_same_v<T, std::string_view>) {
        return NativeToFakeluaStringView(s, v);
    } else if constexpr (std::is_same_v<T, CVar>) {
        ThrowIfMultiCVar(v);
        return v;
    } else if constexpr (std::is_same_v<std::remove_cvref_t<T>, NativeObject *>) {
        return NativeToFakeluaNativeObject(s, v);
    } else if constexpr (std::is_pointer_v<T> && std::is_base_of_v<VarInterface, std::remove_pointer_t<T>>) {
        return NativeToFakeluaVarInterface(s, v);
    } else {
        static_assert(sizeof(T) == 0, "NativeToFakelua: unsupported type T");
    }
}

// FakeLua 转原生
bool FakeluaToNativeBool(State *s, CVar v);
char FakeluaToNativeChar(State *s, CVar v);
unsigned char FakeluaToNativeUchar(State *s, CVar v);
short FakeluaToNativeShort(State *s, CVar v);
unsigned short FakeluaToNativeUshort(State *s, CVar v);
int FakeluaToNativeInt(State *s, CVar v);
unsigned int FakeluaToNativeUint(State *s, CVar v);
long FakeluaToNativeLong(State *s, CVar v);
unsigned long FakeluaToNativeUlong(State *s, CVar v);
long long FakeluaToNativeLonglong(State *s, CVar v);
unsigned long long FakeluaToNativeUlonglong(State *s, CVar v);
float FakeluaToNativeFloat(State *s, CVar v);
double FakeluaToNativeDouble(State *s, CVar v);
std::string FakeluaToNativeString(State *s, CVar v);
std::string_view FakeluaToNativeStringView(State *s, CVar v);
VarInterface *FakeluaToNativeObj(State *s, CVar v);

template<typename T>
T FakeluaToNative(State *s, const CVar v) {
    if constexpr (std::is_same_v<T, bool>) {
        return FakeluaToNativeBool(s, v);
    } else if constexpr (std::is_same_v<T, char>) {
        return FakeluaToNativeChar(s, v);
    } else if constexpr (std::is_same_v<T, unsigned char>) {
        return FakeluaToNativeUchar(s, v);
    } else if constexpr (std::is_same_v<T, short>) {
        return FakeluaToNativeShort(s, v);
    } else if constexpr (std::is_same_v<T, unsigned short>) {
        return FakeluaToNativeUshort(s, v);
    } else if constexpr (std::is_same_v<T, int>) {
        return FakeluaToNativeInt(s, v);
    } else if constexpr (std::is_same_v<T, unsigned int>) {
        return FakeluaToNativeUint(s, v);
    } else if constexpr (std::is_same_v<T, long>) {
        return FakeluaToNativeLong(s, v);
    } else if constexpr (std::is_same_v<T, unsigned long>) {
        return FakeluaToNativeUlong(s, v);
    } else if constexpr (std::is_same_v<T, long long>) {
        return FakeluaToNativeLonglong(s, v);
    } else if constexpr (std::is_same_v<T, unsigned long long>) {
        return FakeluaToNativeUlonglong(s, v);
    } else if constexpr (std::is_same_v<T, float>) {
        return FakeluaToNativeFloat(s, v);
    } else if constexpr (std::is_same_v<T, double>) {
        return FakeluaToNativeDouble(s, v);
    } else if constexpr (std::is_same_v<T, std::string>) {
        return FakeluaToNativeString(s, v);
    } else if constexpr (std::is_same_v<T, std::string_view>) {
        return FakeluaToNativeStringView(s, v);
    } else if constexpr (std::is_same_v<T, CVar>) {
        return v;
    } else {
        static_assert(std::is_pointer_v<T>, "T should be pointer");
        static_assert(std::is_base_of_v<VarInterface, std::remove_pointer_t<T>>, "T should be VarInterface");
        return FakeluaToNativeObj(s, v);
    }
}

void *GetFuncAddr(State *s, JITType type, const std::string_view &name, int &arg_count, bool &is_vararg);

[[noreturn]] void ThrowInterFakeluaException(const std::string &msg);

int GetReentrantCount(State *s);

void AddReentrantCount(State *s);

void SubReentrantCount(State *s);

void Reset(State *s);

class ReentryCounter {
public:
    explicit ReentryCounter(State *s) : s_(s) {
        AddReentrantCount(s_);
    }

    ~ReentryCounter() {
        SubReentrantCount(s_);
    }

private:
    State *s_;
};

// type 指出当前调用方所属的后端：禁止跨后端调用闭包，若 cl 是其他后端编译生成的
// Lua 闭包会直接抛错；原生 C++ 闭包与 load() 源码闭包可在任意后端调用。
// cl 为被调闭包（可空）：带 upvalue 的函数必须传入，否则 _CL 为空指针。
CVar DispatchCall(State *s, void *addr, const CVar *args, int arg_count, JITType type, VarClosure *cl = nullptr);

// 按闭包的 C 形参加减参数再 DispatchCall：缺的补 nil，多的丢掉；vararg 的多余实参打进最后的 Multi。
// pcall/xpcall/gsub 以前按实参个数选函数指针，形参更多时是错误的函数类型（UB）。
CVar DispatchCallClosure(State *state, VarClosure *cl, const CVar *args, int arg_count, JITType type);

CVar AllocMultiCVar(State *s, int count);
void SetMultiCVarElement(CVar &multi, int idx, CVar val);
CVar GetMultiCVarElement(const CVar &multi, int idx);
int GetMultiCVarCount(const CVar &multi);
CVar GetReturnElement(State *s, const CVar &ret_var, std::size_t idx);
CVar UnboxFirstReturn(State *s, const CVar &ret_var);
int64_t CVarToInteger(const CVar &v, int64_t default_val = 0);
double CVarToNumber(const CVar &v, double default_val = 0.0);
bool CVarToBool(const CVar &v, bool default_val);
std::string CVarToString(const CVar &v, const char *default_val);

CVar GetNativeArg(State *s, CVar *args, int n, int idx);

struct PreservedCVarArg {
    CVar raw{};
    bool has_saved_str = false;
    std::string saved_str;
};
PreservedCVarArg PreserveCVarBeforeReset(const CVar &v, bool will_reset);
CVar MaterializePreservedCVar(State *s, const PreservedCVarArg &p);

}// namespace inter

// ---------------------------------------------------------------------------
// std::tuple 支持：自动解包 Multi 返回值
// ---------------------------------------------------------------------------

template<typename T>
struct is_std_tuple : std::false_type {};

template<typename... Ts>
struct is_std_tuple<std::tuple<Ts...>> : std::true_type {};

template<typename T>
inline constexpr bool is_std_tuple_v = is_std_tuple<T>::value;

namespace inter {

template<typename Tuple, std::size_t... I>
void UnpackMultiToTuple(State *s, const CVar &ret_var, Tuple &tuple, std::index_sequence<I...>) {
    ((std::get<I>(tuple) = FakeluaToNative<std::remove_cvref_t<std::tuple_element_t<I, std::remove_cvref_t<Tuple>>>>(s, inter::GetReturnElement(s, ret_var, I))), ...);
}

template<typename T>
decltype(auto) PrepareCallArgBeforeReset(T &&arg, [[maybe_unused]] bool will_reset) {
    using Decayed = std::remove_cvref_t<T>;
    if constexpr (std::is_same_v<Decayed, std::string_view>) {
        return std::string(arg);
    } else if constexpr (std::is_same_v<Decayed, const char *> || std::is_same_v<Decayed, char *>) {
        return arg ? std::string(arg) : std::string{};
    } else if constexpr (std::is_same_v<Decayed, CVar>) {
        return PreserveCVarBeforeReset(arg, will_reset);
    } else {
        return std::forward<T>(arg);
    }
}

template<typename T>
CVar MarshalPreparedCallArg(State *s, T &&prepared) {
    using Decayed = std::remove_cvref_t<T>;
    if constexpr (std::is_same_v<Decayed, PreservedCVarArg>) {
        return MaterializePreservedCVar(s, prepared);
    } else {
        return NativeToFakelua(s, std::forward<T>(prepared));
    }
}

}// namespace inter

// ---------------------------------------------------------------------------
// Call() — 统一调用入口
//
// 支持：
//   1. 普通调用：Call(s, type, "fn", ret, arg1, arg2)
//   2. 自动 vararg：Call(s, type, "sum", ret, 1, 2, 3)  -- 多余参数自动打包成 Multi
// 3. 多返回值：Call(s, type, "fn", std::tie(a, b, c))  -- 自动解包 Multi 到 tuple
// ---------------------------------------------------------------------------

template<typename Ret, typename... Args>
void Call(State *s, JITType type, const std::string_view &name, Ret &&ret, Args &&...args) {
    using RetType = std::remove_cvref_t<Ret>;
    int arg_count = 0;
    bool is_vararg = false;
    const auto addr = inter::GetFuncAddr(s, type, name, arg_count, is_vararg);
    if (__builtin_expect(!addr, 0)) {
        inter::ThrowInterFakeluaException(std::format("Call failed, function {} not found", name));
    }

    const int user_arg_count = static_cast<int>(sizeof...(Args));
    const int fixed_count = is_vararg ? arg_count - 1 : arg_count;

    if (__builtin_expect(user_arg_count > static_cast<int>(kMaxFunctionInputParams), 0)) {
        inter::ThrowInterFakeluaException(std::format("Call failed, function {} too many arguments ({}), max is {}", name, user_arg_count, kMaxFunctionInputParams));
    }

    if (__builtin_expect(!is_vararg && user_arg_count != arg_count, 0)) {
        inter::ThrowInterFakeluaException(std::format("Call failed, function {} arg count not match, need {} get {}", name, arg_count, user_arg_count));
    }

    const bool will_reset = !inter::GetReentrantCount(s);
    CVar call_cvars[kMaxFunctionInputParams] = {};
    if constexpr (sizeof...(Args) == 0) {
        if (will_reset) {
            inter::Reset(s);
        }
    } else {
        // 先保存可能指向旧 temp_heap 的 string_view / const char* / CVar 字符串，再 Reset，避免被新实参原地覆盖。
        auto prepared_args = std::tuple<decltype(inter::PrepareCallArgBeforeReset(std::forward<Args>(args), will_reset))...>{
                inter::PrepareCallArgBeforeReset(std::forward<Args>(args), will_reset)...};
        if (will_reset) {
            inter::Reset(s);
        }
        std::apply(
                [&](auto &&...items) {
                    int idx = 0;
                    ((call_cvars[idx++] = inter::MarshalPreparedCallArg(s, std::forward<decltype(items)>(items))), ...);
                },
                std::move(prepared_args));
    }
    inter::ReentryCounter rc(s);

    // vararg：将多余参数打包为 Multi
    if (__builtin_expect(is_vararg, 0)) {
        const int vararg_count = user_arg_count - fixed_count;
        CVar multi = inter::AllocMultiCVar(s, vararg_count > 0 ? vararg_count : 0);
        for (int i = 0; i < vararg_count; ++i) {
            inter::SetMultiCVarElement(multi, i, call_cvars[fixed_count + i]);
        }
        call_cvars[fixed_count] = multi;
        // 清零 fixed_count 之后的槽位（已移入 multi）
        for (int i = fixed_count + 1; i < arg_count; ++i) call_cvars[i] = CVar{};
    }

    // 分发调用
    CVar ret_var = inter::DispatchCall(s, addr, call_cvars, arg_count, type);

    // 返回值处理：自动解包 tuple / 单值
    if constexpr (is_std_tuple_v<RetType>) {
        constexpr std::size_t N = std::tuple_size_v<RetType>;
        inter::UnpackMultiToTuple(s, ret_var, ret, std::make_index_sequence<N>{});
    } else if constexpr (std::is_same_v<RetType, CVar>) {
        ret = inter::FakeluaToNative<RetType>(s, ret_var);
    } else {
        ret = inter::FakeluaToNative<RetType>(s, inter::UnboxFirstReturn(s, ret_var));
    }
}

// NativeObject — 完全由 C++ 管理的持久对象，跨帧存活
//
// 设计原则：
//   - 数据存在 C++ 堆，与 fakelua 的 arena（每帧 reset）完全隔离
//   - 通过 Wrap(State*) 在当前帧内生成一个轻量 VarTable 壳，供 lua 访问
//   - VarTable 壳帧末自动消亡，NativeObject 本身由用户负责 Create/Destroy
//   - lua 通过 player.hp / player.hp = 123 读写字段，底层走 spec_get/spec_set
//   - 嵌套对象：SetObject("inventory", inv_obj)，lua 侧 player.inventory.item 透明访问
//   - 两种归属：组对象（group_id != 0，批量释放）和全局对象（group_id == 0，按 string key 索引，单独释放）
struct NativeField;
using NativeMethod = std::function<CVar(NativeObject *self, State *s, CVar *args, int n)>;

namespace math {
void RegisterMathLibraryApi(State *s);
}

namespace table {
void RegisterTableLibraryApi(State *s);
}

namespace io {
void RegisterIoLibraryApi(State *s);
}

class NativeObject {
public:
    // 禁止拷贝
    NativeObject(const NativeObject &) = delete;
    NativeObject &operator=(const NativeObject &) = delete;

    // 元信息读取
    [[nodiscard]] const std::string &GetTypeName() const;
    [[nodiscard]] bool Alive() const;
    [[nodiscard]] int64_t GetId() const;
    void SetId(int64_t id);
    [[nodiscard]] int64_t GetGroupId() const;
    void SetGroupId(int64_t group_id);
    [[nodiscard]] size_t Size() const;// 字段数量
    [[nodiscard]] bool Has(std::string_view key) const;

    // 成员方法注册
    void RegisterMethod(std::string_view name, NativeMethod method);
    [[nodiscard]] bool HasMethod(std::string_view name) const;
    void UnregisterMethod(std::string_view name);

    // 字段写入
    void SetNil(std::string_view key);
    void SetInt(std::string_view key, int64_t val);
    void SetFloat(std::string_view key, double val);
    void SetBool(std::string_view key, bool val);
    void SetString(std::string_view key, std::string_view val);
    void SetObject(std::string_view key, NativeObject *obj);// 嵌套对象（不拥有）

    // 字段读取
    [[nodiscard]] int64_t GetInt(std::string_view key, int64_t default_val = 0) const;
    [[nodiscard]] double GetFloat(std::string_view key, double default_val = 0.0) const;
    [[nodiscard]] bool GetBool(std::string_view key, bool default_val = false) const;
    [[nodiscard]] std::string GetString(std::string_view key, std::string_view default_val = "") const;
    [[nodiscard]] NativeObject *GetObject(std::string_view key) const;

    // 批量操作
    void Del(std::string_view key);
    void Clear();

    // ---- 对象级变更版本号（增量存档 / C++ 镜像同步 / UI 缓存失效）----
    // 语义边界：只描述「这个对象自身」，不包含它的子树。
    //   * 本对象自身的写入（字段、方法、id/group、finalizer、Clear、直接子对象的挂载/卸载）
    //     会让本对象的版本号单调变大；
    //   * 子对象内部的写入只改变子对象自己的版本号，不会改变本对象；
    //   * 所有读操作都不改变版本号。
    // 返回的是全局单调时间戳，不是计数器；只应与同一对象自己上一次记录的版本号比较，
    // 不应跨对象比较大小。
    // 调用方：记下 v = obj->GetVersion()；之后用 obj->IsChangedSince(v) 做 O(1) 判断。
    // 需要「整棵子树」粒度时，调用方自行遍历对象图、记录读到的每个对象的版本集合，
    // 再在上层聚合判断（遍历只读指针，成本远低于字段序列化）。
    // 版本号不写入存档、不改变既有数据格式；对象销毁后仍保留最后一次版本号。
    [[nodiscard]] uint64_t GetVersion() const;
    [[nodiscard]] bool IsChangedSince(uint64_t version) const;

    // 显式标记本对象（仅本对象，不含父对象/子对象）已变更。
    // 用于通过字段写入无法表达的副作用修改，例如 native/container 内部容器内容、
    // 外部资源状态（io/socket 等）改变。
    void MarkModified();

    // 调试自检（编译期开关）：仅当库以 FAKELUA_NATIVE_OBJECT_DEBUG_HASH 编译时，
    // 每次写入才维护内容哈希；SelfCheck 重新计算本对象字段/方法的内容哈希并与记录值
    // 比对，用于交叉验证是否有写入点漏标版本。
    // 默认构建不包含哈希字段与维护逻辑：SetVersionDebugEnabled 为空操作，
    // SelfCheck 恒返回 true（不做任何检查）。
    // 不做子树递归：版本号是对象自身粒度，且不再维护父子边，
    // recursive 参数为兼容保留、当前被忽略。
    static void SetVersionDebugEnabled(bool enabled);
    [[nodiscard]] static bool SelfCheck(const NativeObject *obj, bool recursive = true);

    // 销毁回调
    // 设置 NativeObject 被 Destroy 时（含管理器 Clear / DestroyGroup）的回调，
    // 用于释放该对象拥有的 C++ 资源（如 socket）。回调内不应再操作 Lua 状态。
    void SetFinalizer(const std::function<void(NativeObject *self)> &fn);

    // 枚举所有字段（只读快照）
    enum class FieldKind { Nil, Int, Float, Bool, String, Object, Table };
    void ForEach(const std::function<void(std::string_view key, FieldKind kind)> &fn) const;

    // CVar ↔ NativeObject 转换
    // Wrap：在当前帧 arena 中生成轻量 VarTable 壳，供 lua 访问（壳帧末自动消亡）。
    //       不递归 Wrap 嵌套 NativeObject，也不急切填充 spec_keys/spec_vals；
    //       pairs/next/GET_TABLE_ENTRY 首次遍历时再建快照，嵌套对象以轻量壳出现。
    // Unwrap：从 Wrap 出的 CVar 壳还原 NativeObject*（通过 spec_get 特征识别）
    [[nodiscard]] CVar Wrap(State *s) const;
    static NativeObject *Unwrap(CVar v);

private:
    struct Impl;
    Impl *impl_;
    // 对象级版本戳保存在 NativeObject 本身（不随 Impl 释放），
    // 因此 Destroy 之后仍能查到最后一次版本，保持单调性。
    uint64_t version_ = 0;

    explicit NativeObject(std::string type_name);
    ~NativeObject();

    // 版本号内部维护：TouchVersion 只提升本对象自身（O(1)，无任何父子边簿记）。
    void TouchVersion();
#if defined(FAKELUA_NATIVE_OBJECT_DEBUG_HASH)
    // 调试哈希维护（仅调试构建存在）。
    void RefreshDebugHash();
    [[nodiscard]] static uint64_t ComputeContentHash(const NativeObject *obj);
#endif

    // 内部申请与释放（只能由 NativeObjectManager 管理调配）
    // 约束：销毁前必须先从所有父对象的字段中移除该对象（Del/SetNil/Clear 或覆盖字段）。
    // 实现不维护父子边索引，无法自动通知或清空父对象字段；销毁仍被引用/嵌套的对象
    // 属于调用方错误（父对象字段会保持悬空指针）。整组销毁（DestroyGroup/Clear）不受此限，
    // 因为组内对象同时销毁。
    static NativeObject *Create(int64_t group_id, std::string type_name, int64_t id = 0);
    static void Destroy(NativeObject *obj);

    // 内部字段转换接口
    void SetFromCVar(std::string_view key, CVar v);
    [[nodiscard]] CVar GetAsCVar(std::string_view key, State *s) const;

    friend class NativeObjectManager;
    friend CVar NativeSpecGet(VarTable *tbl, CVar k, bool *finish);
    friend void NativeSpecSet(VarTable *tbl, CVar k, CVar v, bool *finish);
    friend void RefreshSpecKeys(VarTable *tbl, const NativeObject *obj, State *s);
    friend CVar NativeFieldToCVar(const NativeField &field, State *s);
    friend CVar NativeMethodBridge(VarClosure *cl, CVar vararg_cvar);
    friend NativeField CVarToNativeField(CVar v);
    friend void RegisterNativeObjectApi(State *s);
    friend void math::RegisterMathLibraryApi(State *s);
    friend void table::RegisterTableLibraryApi(State *s);
    friend void io::RegisterIoLibraryApi(State *s);
    friend CVar inter::NativeToFakeluaNativeObject(State *s, const NativeObject *obj);
};

// ---------------------------------------------------------------------------
// Host-side helpers for writing native callbacks and probing script entries.
//
// The kernel does all three through inter::, but that is an implementation detail
// of the interpreter and the JIT: hosts (flua, embedders) should not depend on it.
// ---------------------------------------------------------------------------

// Argument idx read as an integer: int/float/bool/numeric string all work; nil or
// a non-convertible value yields default_val.
int64_t GetNativeIntArg(State *s, CVar *args, int n, int idx, int64_t default_val = 0);

// The same tolerant read for the other scalar types. Float accepts int and numeric
// string; bool strictly follows Lua truthiness (nil/missing yields default_val,
// false yields false, all other values including 0/0.0/"" yield true); string accepts only string values.
// Missing argument (idx >= n) always gives default_val.
double GetNativeFloatArg(State *s, CVar *args, int n, int idx, double default_val = 0.0);
bool GetNativeBoolArg(State *s, CVar *args, int n, int idx, bool default_val = false);
std::string GetNativeStringArg(State *s, CVar *args, int n, int idx, const char *default_val = "");

// The nil result to return from a native callback.
CVar NativeNil(State *s);

// Scalar results for a native callback, mirroring the readers above.
CVar NativeBool(State *s, bool val);
CVar NativeInt(State *s, int64_t val);
CVar NativeFloat(State *s, double val);
// Strings are copied into the state's string arena, valid for the current frame.
CVar NativeString(State *s, const std::string &val);

// Whether the script defines an entry function called name: GetFuncAddr returns
// nullptr when it is missing (only Call turns that into an error), so this is a
// plain yes/no probe a host can run before invoking.
[[nodiscard]] bool HasEntryFunction(State *s, JITType type, const std::string_view &name);

// RegisterNativeFunction — 注册 C++ 函数供 lua 脚本调用
using NativeFuncCallback = std::function<CVar(State *, CVar *, int)>;
using NativeVarFuncCallback = std::function<VarInterface *(State *, const std::vector<VarInterface *> &)>;

void RegisterNativeFunction(State *s, const std::string &name, int arg_count, bool is_vararg, NativeFuncCallback callback);

namespace math {
void RegisterMathLibraryApi(State *s);
}

namespace table {
void RegisterTableLibraryApi(State *s);
}

void RegisterNativeVarFunction(State *s, const std::string &name, int arg_count, bool is_vararg, NativeVarFuncCallback callback);

// 模板重载：把「首参是 State* 的 C++ 可调用对象」包成原生函数。
// 模板形参是 <Ret, Args...>，所以函数类型必须写成 std::function<...> 才能被拆开，
// 只有一种正确写法（参数类型逐个列在 Ret 之后）：
//
//     RegisterNativeFunction(s, "describe", false,
//         std::function<std::string(State *, int64_t)>([](State *, int64_t id) {
//             return std::to_string(id);
//         }));
//
// 写成 RegisterNativeFunction<std::string(State *, int64_t)>(...) 会把整个函数类型
// 当成 Ret，展开出一堆「function cannot return function type」的错。需要参数默认值或
// 可变参数时，用上面的 5 参回调形式自己读参数（GetNativeIntArg / GetNativeStringArg）。
template<typename Ret, typename... Args>
void RegisterNativeFunction(State *s, const std::string &name, bool is_vararg, std::function<Ret(State *, Args...)> func) {
    static_assert(!std::is_function_v<Ret>, "RegisterNativeFunction: Ret is a function type, so the signature was passed as a template argument. "
                                            "Write std::function<Ret(State*, Args...)> instead - see the example above RegisterNativeFunction.");
    constexpr int arg_count = static_cast<int>(sizeof...(Args));
    RegisterNativeFunction(s, name, arg_count, is_vararg, [func](State *state, CVar *args, int n) -> CVar {
        auto unpack_helper = [state, args, n]<std::size_t... I>(std::index_sequence<I...>) {
            return std::make_tuple(inter::FakeluaToNative<std::remove_cvref_t<Args>>(state, inter::GetNativeArg(state, args, n, static_cast<int>(I)))...);
        };
        auto call_tuple = unpack_helper(std::make_index_sequence<sizeof...(Args)>{});
        if constexpr (std::is_void_v<Ret>) {
            std::apply([state, &func](auto &&...unpacked_args) { func(state, std::forward<decltype(unpacked_args)>(unpacked_args)...); }, call_tuple);
            return inter::NativeToFakeluaNil(state);
        } else {
            Ret ret_val = std::apply([state, &func](auto &&...unpacked_args) { return func(state, std::forward<decltype(unpacked_args)>(unpacked_args)...); }, call_tuple);
            return inter::NativeToFakelua(state, ret_val);
        }
    });
}

// NativeObjectManager — 原生对象批处理注册管理器 (type_name, id) -> NativeObject*
// 所有 NativeObject 必须归属于某一个 Group Arena，释放只能通过 DestroyGroup 统一批处理进行
//
// 每个 State 一份，用 State::GetNativeObjectManager() 取。对象、分组、全局对象、id 发号
// 都不跨 State 共享：State 是单线程实体，跨线程的用法是每线程一份 State，共享一个管理器
// 就等于让多个线程并发改同一批容器。
class NativeObjectManager {
public:
    ~NativeObjectManager() {
        Clear();
    }

    NativeObjectManager(const NativeObjectManager &) = delete;
    NativeObjectManager &operator=(const NativeObjectManager &) = delete;

    // 1. 申请/定义组 (Group Arena) 统一由管理器自增发号分配
    int64_t CreateGroup();

    // 2. 在指定组内申请 NativeObject（group_id 必需 != 0）
    NativeObject *Create(int64_t group_id, const std::string &type_name, int64_t id = 0);
    NativeObject *Get(const std::string &type_name, int64_t id) const;

    // 3. 一口气释放此 group 批处理空间下的所有对象（不允许单独销毁单个对象）
    size_t DestroyGroup(int64_t group_id);
    void Clear();

    // 4. 单独销毁一个对象（不影响所属 group 中的其他对象）
    bool DestroySingle(const std::string &type_name, int64_t id);

    // 5. 全局对象：通过 string key 直接索引，无需 group_id（类似 _G.xxx）
    //    全局对象不属于任何 group，group_id 为 0，生命周期由 GlobalDestroy / Clear 管理。
    NativeObject *GlobalCreate(const std::string &key, const std::string &type_name, int64_t id = 0);
    NativeObject *GlobalGet(const std::string &key) const;
    bool GlobalDestroy(const std::string &key);

private:
    // 只能由 State 构造：管理器是 State 的一部分，不存在游离的实例。要用就走
    // State::GetNativeObjectManager()（C++ 侧用自由函数 GetNativeObjectManager(State *)）。
    friend class State;

    explicit NativeObjectManager(State *owner) : owner_(owner) {
    }

    struct PairHash {
        size_t operator()(const std::pair<std::string, int64_t> &p) const {
            return std::hash<std::string>()(p.first) ^ (std::hash<int64_t>()(p.second) << 1);
        }
    };

    std::unordered_map<std::pair<std::string, int64_t>, NativeObject *, PairHash> objects_;
    std::unordered_map<int64_t, std::vector<NativeObject *>> group_objects_;
    std::unordered_map<std::string, NativeObject *> global_objects_;// key -> obj（全局对象）
    std::vector<NativeObject *> zombies_;                           // Destroy 后仍可能被 Lua wrap 引用，等 Clear 再释放
    int64_t next_auto_group_id_ = 0;
    int64_t next_auto_obj_id_ = 0;
    State *owner_;// 所属 State，Clear 时要通知模块清掉指向这些对象的缓存
};

// RegisterNativeObjectApi — 自动向 State 注册内置原生对象 API：
//   - new_native_group() -> group_id (申请/分配一个新的唯一 Group 批处理空间 ID)
//   - new_native_obj(group_id, type, id) -> NativeObject (在指定 group 中申请对象)
//   - get_native_obj(type, id) -> NativeObject (Wrap 壳) 或 nil
//   - del_native_group(group_id) -> count (一口气注销释放整组空间的所有对象)
//   - new_global_obj(key, type) -> NativeObject (通过 string key 创建全局对象，无需 group_id)
//   - get_global_obj(key) -> NativeObject (Wrap 壳) 或 nil (按 string key 查找全局对象)
//   - del_global_obj(key) -> bool (按 string key 销毁单个全局对象)
void RegisterNativeObjectApi(State *s);

// 取某个 State 的原生对象管理器。State 对外是不透明类型，所以用自由函数暴露。
NativeObjectManager &GetNativeObjectManager(State *s);

}// namespace fakelua
