// flua -- the FakeLua script host.
//
// Standard lifecycle: init once -> update repeatedly -> fini once before exit.
//
// Why every frame has to be its own top-level Call: fakelua has no GC, so the
// frame arena is only reset when a top-level Call starts (reentrant count back
// to zero). A `while true` loop inside one Lua Call keeps that arena alive
// forever and per-request tables/strings pile up without bound (memory leak).
// update therefore does one frame of work (pump IO/timers, dispatch requests);
// the loop and the frame boundary are driven from here.
//
// Pacing is up to the script: the host adds no sleep and calls update again as
// soon as it returns. A service that wants a fixed cadence calls os.sleep(ms)
// itself (fakelua's os.sleep takes milliseconds).
//
// Graceful exit -- both run fini first:
//   - update() returns non-zero: exit with that code;
//   - flua.set_exit(code) from Lua: flags the request, takes effect once the
//     current update returns.
// os.exit stays a hard exit that skips fini; use the above when cleanup matters.
// Signals are deliberately not handled here: what SIGINT/SIGTERM should do is the
// application's decision, so install a handler if you need one.
//
// Fixed entry points, always package "main" -- there are no flags to rename
// them, so every app is written the same way:
//     package "main"
//     function init() ... end      -- called once at startup
//     function update() ... end    -- called every frame
//     function fini() ... end      -- called once before exit
//
// Usage: flua <file.lua | dir/> [options]
//   --once           run init + fini only, without the update loop
//                    (one-shot script / self-check)
//   --jit_type=n     0=tcc 1=gcc 2=interp 4=llvm (default 0; 4 requires FAKELUA_ENABLE_LLVM=ON)
//   --mode=kernel    reject float literals and '/' at compile time
//   --debug          enable debug mode
//
// Services whose logic is entirely in Lua can use flua's built-in modules (e.g.
// sqlite.open for lookup tables) and need no C++ host of their own.
#include "fakelua.h"
#include "gflags/gflags.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#if defined(__APPLE__)
#include <mach-o/dyld.h>
#elif defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

using namespace fakelua;

// Command-line flags
DEFINE_bool(debug, false, "enable debug mode");
DEFINE_bool(once, false, "run init + fini only, without the update loop (one-shot script)");
DEFINE_int32(jit_type, 0, "jit type: 0=tcc, 1=gcc, 2=interp, 4=llvm (if built with FAKELUA_ENABLE_LLVM=ON)");
DEFINE_string(mode, "default", "language profile: default, or kernel (reject float literals and '/')");
DEFINE_string(aot_out, "", "AOT: compile one or more script files (or a directory) to a standalone executable at this path (requires a static build; link deps are read from fakelua_aot_deps.txt next to flua)");
// 常驻服务会把 stdout 当日志用，编译期的 INFO 噪音盖掉真实错误，所以宿主默认只到 Warn。
DEFINE_int32(log_level, static_cast<int>(LogLevel::Warn), "min log level: 0=Trace 1=Debug 2=Info 3=Warn 4=Error 5=Critical 6=Off");

namespace {

// Fixed paradigm: the entry points are hard-coded to the three functions of
// package "main"; no renaming flags are accepted.
constexpr const char *kInitEntry = "main.init";
constexpr const char *kUpdateEntry = "main.update";
constexpr const char *kFiniEntry = "main.fini";

std::atomic<bool> g_exit_requested{false};
std::atomic<int> g_exit_code{0};

bool ExitRequested() {
    return g_exit_requested.load(std::memory_order_acquire);
}

// Lua-side exit hook: flua.set_exit([code]). It only flags the request and
// returns; the current update frame runs to completion. The stored code is the
// process exit code when update itself returns 0.
void RegisterExitApi(State *s) {
    RegisterNativeFunction(s, "flua.set_exit", 0, true, [](State *state, CVar *args, int n) -> CVar {
        const int code = static_cast<int>(GetNativeIntArg(state, args, n, 0, 0));
        g_exit_code.store(code, std::memory_order_relaxed);
        g_exit_requested.store(true, std::memory_order_release);
        return NativeNil(state);
    });
}

// init/update/fini must return an integer. Call converts the result with
// FakeluaToNative<int>, so a missing return (nil) or any other type fails the
// process instead of being treated as 0.
int ReadEntryCode(State *s, JITType jit, const char *name) {
    int code = 0;
    Call(s, jit, name, code);
    return code;
}

// The argument is either a single .lua file or a directory (every .lua inside
// is compiled, in filename order).
std::vector<std::string> CollectLuaFiles(const std::string &path) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (fs::is_directory(path, ec)) {
        std::vector<std::string> files;
        for (const auto &entry: fs::directory_iterator(path, ec)) {
            if (entry.is_regular_file() && entry.path().extension() == ".lua") {
                files.push_back(entry.path().string());
            }
        }
        // Cross-file references resolve at runtime, so the order does not
        // change semantics; sorting is only for reproducible builds.
        std::sort(files.begin(), files.end());
        if (ec) {
            std::cerr << "flua: cannot read " << path << ": " << ec.message() << "\n";
            std::exit(1);
        }
        if (files.empty()) {
            std::cerr << "flua: no .lua file under " << path << "\n";
            std::exit(1);
        }
        return files;
    }
    return {path};
}

[[noreturn]] void ReportMissingEntry(const char *name) {
    std::cerr << "flua: entry '" << name << "' not found.\n"
              << "      flua always calls init / update / fini from package \"main\"; the script needs:\n"
              << "        package \"main\"\n"
              << "        function init() ... end\n"
              << "        function update() ... end\n"
              << "        function fini() ... end\n";
    std::exit(1);
}

// Runs init -> update* -> fini and returns the process exit code. A failed init
// (non-zero return or exception) skips fini.
int RunLifecycle(State *s, JITType jit) {
    int exit_code = 0;

    // Fixed paradigm: all three entries are mandatory (except update under
    // --once).
    if (!HasEntryFunction(s, jit, kInitEntry)) {
        ReportMissingEntry(kInitEntry);
    }
    const bool loop = !FLAGS_once;
    if (loop && !HasEntryFunction(s, jit, kUpdateEntry)) {
        ReportMissingEntry(kUpdateEntry);
    }
    if (!HasEntryFunction(s, jit, kFiniEntry)) {
        ReportMissingEntry(kFiniEntry);
    }

    bool init_ok = false;
    try {
        const int init_code = ReadEntryCode(s, jit, kInitEntry);
        if (init_code != 0) {
            exit_code = init_code;
            std::cerr << "flua: init returned " << init_code << ", exit\n";
        } else {
            init_ok = true;
        }
    } catch (const std::exception &e) {
        std::cerr << "flua: init failed: " << e.what() << "\n";
        exit_code = 1;
    }

    if (init_ok && loop) {
        while (!ExitRequested()) {
            int update_code = 0;
            try {
                update_code = ReadEntryCode(s, jit, kUpdateEntry);
            } catch (const std::exception &e) {
                std::cerr << "flua: update failed: " << e.what() << "\n";
                exit_code = 1;
                break;
            }
            if (update_code != 0) {
                exit_code = update_code;
                break;
            }
        }
    }
    // set_exit(code) supplies the exit code when the frame itself returned 0.
    // A non-zero return from update wins over set_exit.
    if (init_ok && exit_code == 0 && ExitRequested()) {
        exit_code = g_exit_code.load(std::memory_order_relaxed);
    }

    // init succeeded -> run fini: cleanup is needed on update errors and on
    // requested exits alike. fini must still return an integer, but that value
    // is not the process exit code. A missing return or any other exception
    // fails the process.
    if (init_ok) {
        try {
            (void) ReadEntryCode(s, jit, kFiniEntry);
        } catch (const std::exception &e) {
            std::cerr << "flua: fini failed: " << e.what() << "\n";
            exit_code = 1;
        }
    }
    return exit_code;
}

// ── AOT：把单个 Lua 文件编译成独立可执行文件 ──
// 链路：本进程用 aot_mode 生成完整 C 翻译单元 → 系统 gcc 编译成 .o →
// 与胶水 main.o、静态 libfakelua.a 及依赖一起链接成 exe。
// 依赖清单 fakelua_aot_deps.txt 由 CMake 在静态构建时生成到 flua 同目录，
// 所以本功能只在 -DFAKELUA_BUILD_SHARED=OFF 的构建里可用。

std::filesystem::path AotExeDir() {
    std::error_code ec;
#if defined(__linux__)
    auto p = std::filesystem::read_symlink("/proc/self/exe", ec);
    if (!ec) return p.parent_path();
#elif defined(__APPLE__)
    char buf[1024];
    uint32_t size = sizeof(buf);
    if (_NSGetExecutablePath(buf, &size) == 0) return std::filesystem::path(buf).parent_path();
#elif defined(_WIN32)
    char buf[MAX_PATH];
    if (::GetModuleFileNameA(nullptr, buf, static_cast<DWORD>(sizeof(buf))) > 0) {
        return std::filesystem::path(buf).parent_path();
    }
#endif
    return {};
}

std::string AotQuote(const std::string &s) {
#if defined(_WIN32)
    std::string out = "\"";
    for (char c: s) {
        if (c == '"' || c == '\\') out += '\\';
        out += c;
    }
    out += '"';
    return out;
#else
    std::string out = "'";
    for (char c: s) {
        if (c == '\'') out += "'\\''";
        else out += c;
    }
    out += "'";
    return out;
#endif
}

bool AotRunCmd(const std::string &cmd) {
    const int rc = std::system(cmd.c_str());
    if (rc != 0) {
        std::fprintf(stderr, "flua --aot: command failed (status %d): %s\n", rc, cmd.c_str());
        return false;
    }
    return true;
}

struct AotDeps {
    std::vector<std::string> include_dirs;
    std::vector<std::string> defines;
    std::vector<std::string> libraries;// 归档路径，保持清单顺序（fakelua 在最后）
    std::vector<std::string> libflags; // -pthread / -ldl 这类系统旗标
};

bool AotLoadDeps(const std::filesystem::path &path, AotDeps &out) {
    std::ifstream ifs(path);
    if (!ifs.is_open()) return false;
    std::string line;
    while (std::getline(ifs, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line.front() == '#') continue;
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = line.substr(0, eq);
        const std::string value = line.substr(eq + 1);
        if (value.empty()) continue;// genex 条件跳过的 INTERFACE 目标是空行，跳过
        if (key == "INCLUDE_DIR") out.include_dirs.push_back(value);
        else if (key == "DEFINE") out.defines.push_back(value);
        else if (key == "LIBRARY") out.libraries.push_back(value);
        else if (key == "LIBFLAG") out.libflags.push_back(value);
    }
    return !out.libraries.empty();
}

std::filesystem::path AotSelfExePath() {
#if defined(__linux__)
    std::error_code ec;
    auto p = std::filesystem::read_symlink("/proc/self/exe", ec);
    if (!ec) return p;
#endif
    return {};
}

bool AotSdkTrailerInfo(const std::filesystem::path &exe, uint64_t &payload_size, uint64_t &payload_off) {
    std::ifstream ifs(exe, std::ios::binary);
    if (!ifs) return false;
    ifs.seekg(0, std::ios::end);
    const auto sz = static_cast<uint64_t>(ifs.tellg());
    if (sz < 16) return false;
    char magic[8];
    ifs.seekg(static_cast<std::streamoff>(sz - 8));
    ifs.read(magic, 8);
    if (!ifs || std::string(magic, 8) != "FLSDK001") return false;
    char size_bytes[8];
    ifs.seekg(static_cast<std::streamoff>(sz - 16));
    ifs.read(size_bytes, 8);
    if (!ifs) return false;
    uint64_t n = 0;
    uint64_t basev = 1;
    for (int i = 0; i < 8; ++i) {
        n += static_cast<unsigned char>(size_bytes[i]) * basev;
        basev *= 256;
    }
    if (n == 0 || n + 16 > sz) return false;
    payload_size = n;
    payload_off = sz - 16 - n;
    return true;
}

bool AotExtractEmbeddedSdk(const std::filesystem::path &exe, const std::filesystem::path &dest_dir, std::filesystem::path &deps_out) {
    uint64_t payload_size = 0, payload_off = 0;
    if (!AotSdkTrailerInfo(exe, payload_size, payload_off)) {
        std::fprintf(stderr, "flua --aot: no embedded FLSDK001 sdk in %s\n", exe.string().c_str());
        return false;
    }
    std::error_code ec;
    std::filesystem::create_directories(dest_dir, ec);
    if (ec) return false;
    const auto tar_path = dest_dir / ".sdk.tar";
    {
        std::ostringstream cmd;
        cmd << "dd if=" << AotQuote(exe.string()) << " of=" << AotQuote(tar_path.string())
            << " bs=1M iflag=skip_bytes,count_bytes skip=" << payload_off
            << " count=" << payload_size << " status=none";
        if (!AotRunCmd(cmd.str())) return false;
    }
    if (!AotRunCmd("tar -xf " + AotQuote(tar_path.string()) + " -C " + AotQuote(dest_dir.string()))) return false;
    std::filesystem::remove(tar_path, ec);
    deps_out = dest_dir / "fakelua_aot_deps.txt";
    if (!std::filesystem::is_regular_file(deps_out)) {
        std::fprintf(stderr, "flua --aot: extracted sdk missing fakelua_aot_deps.txt\n");
        return false;
    }
    return true;
}

bool AotPropagateEmbeddedSdk(const std::filesystem::path &src_exe, const std::filesystem::path &dst_exe) {
    uint64_t payload_size = 0, payload_off = 0;
    if (!AotSdkTrailerInfo(src_exe, payload_size, payload_off)) {
        std::fprintf(stderr, "flua --aot: cannot propagate sdk; source has no FLSDK001: %s\n", src_exe.string().c_str());
        return false;
    }
    uint64_t dst_ps = 0, dst_po = 0;
    if (AotSdkTrailerInfo(dst_exe, dst_ps, dst_po)) {
        const auto strip = dst_exe.string() + ".strip";
        if (!AotRunCmd("head -c " + std::to_string(dst_po) + " " + AotQuote(dst_exe.string()) + " > " + AotQuote(strip))) return false;
        std::error_code ec;
        std::filesystem::rename(strip, dst_exe, ec);
        if (ec) return false;
        std::filesystem::permissions(dst_exe,
            std::filesystem::perms::owner_all | std::filesystem::perms::group_read | std::filesystem::perms::group_exec |
                std::filesystem::perms::others_read | std::filesystem::perms::others_exec,
            ec);
    }
    {
        std::ostringstream cmd;
        cmd << "dd if=" << AotQuote(src_exe.string()) << " of=" << AotQuote(dst_exe.string())
            << " bs=1M iflag=skip_bytes,count_bytes oflag=append conv=notrunc skip=" << payload_off
            << " count=" << (payload_size + 16) << " status=none";
        if (!AotRunCmd(cmd.str())) return false;
    }
    return true;
}

void AotResolveDepsPaths(AotDeps &deps, const std::filesystem::path &root) {
    auto resolve = [&](std::string &p) {
        if (p.empty()) return;
        if (p.front() == '/') return;
        p = (root / p).string();
    };
    for (auto &d : deps.include_dirs) resolve(d);
    for (auto &l : deps.libraries) resolve(l);
}

// AOT 胶水：支持单文件与多文件/目录 AOT。
// 各翻译单元经由 <prefix>__fakelua_bind / <prefix>__fakelua_aot_manifest 暴露给胶水：
// 先对全部单元完成 bind 与函数注册（保证跨 package 调用可见），再依次执行各单元的
// __fakelua_init，最后按 package "main" 的 init/update/fini 生命周期运行。
struct AotUnitSpec {
    std::string source_path;
    std::string display_name;
    std::string symbol_prefix;
    std::filesystem::path c_path;
    std::filesystem::path o_path;
};

std::string EscapeCString(const std::string &s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        if (c == '\\') out += "\\\\";
        else if (c == '"') out += "\\\"";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\t') out += "\\t";
        else out.push_back(static_cast<char>(c));
    }
    return out;
}

std::string BuildAotGlueMain(const std::vector<AotUnitSpec> &units) {
    std::ostringstream oss;
    oss << R"GLUEHEAD(#include "fakelua.h"
#include "jit/code_binding.h"
#include "jit/vm_function.h"
#include "native/table/native_table.h"
#include "state/state.h"
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <format>
#include <string>
#include <vector>

using namespace fakelua;

extern "C" {
typedef struct FlAotFunction {
    const char *lua_name;
    const void *addr;
    int params_count;
    int is_vararg;
} FlAotFunction;
typedef void *(*FlAotBindFn)(void *, void *, void *, const char *, int64_t (*)(void *, const char *, size_t), void *, const void *, void *, int *, const bool *);
)GLUEHEAD";
    for (const auto &u : units) {
        oss << "extern const FlAotFunction " << u.symbol_prefix << "__fakelua_aot_manifest[];\n";
        oss << "extern const unsigned int " << u.symbol_prefix << "__fakelua_aot_manifest_count;\n";
        oss << "extern void *" << u.symbol_prefix
            << "__fakelua_bind(void *, void *, void *, const char *, int64_t (*)(void *, const char *, size_t), void *, const void *, void *, int *, const bool *);\n";
    }
    oss << R"GLUEMID(}

namespace {
struct FlAotUnit {
    const char *name;
    FlAotBindFn bind;
    const FlAotFunction *manifest;
    unsigned int manifest_count;
};
std::atomic<bool> g_aot_exit_requested{false};
std::atomic<int> g_aot_exit_code{0};
int ReadAotEntryCode(State *s, const char *name) {
    int code = 0;
    Call(s, JIT_GCC, name, code);
    return code;
}
}// namespace

int main(int argc, char **argv) {
    std::vector<std::string> program_args;
    for (int i = 1; i < argc; ++i) program_args.emplace_back(argv[i]);
    StateConfig cfg;
    cfg.log_level = LogLevel::Warn;
    const FakeluaStateGuard guard{cfg};
    State *s = guard.GetState();
    s->SetProgramArgs(std::move(program_args));
    try {
        RegisterNativeFunction(s, "flua.set_exit", 0, true, [](State *state, CVar *args, int n) -> CVar {
            g_aot_exit_code.store(static_cast<int>(GetNativeIntArg(state, args, n, 0, 0)));
            g_aot_exit_requested.store(true);
            return NativeNil(state);
        });
        // flua.args()：兼容旧样例；新代码优先用 os.argc()/os.argv(i)/os.args()。
        // 与 selfhost/src/driver.lua 的胶水模板同一语义，改一处须改另一处。
        RegisterNativeFunction(s, "flua.args", 0, false, [](State *state, CVar *, int) -> CVar {
            const auto &pargs = state->GetProgramArgs();
            CVar tbl = table::TableHelper::CreateTable(state);
            for (size_t i = 0; i < pargs.size(); ++i) {
                table::TableHelper::SetTableInt(state, tbl, static_cast<int64_t>(i + 1), inter::NativeToFakeluaString(state, pargs[i]));
            }
            return tbl;
        });
        const FlAotUnit kUnits[] = {
)GLUEMID";
    for (const auto &u : units) {
        oss << "            {\"" << EscapeCString(u.display_name) << "\", &" << u.symbol_prefix << "__fakelua_bind, "
            << u.symbol_prefix << "__fakelua_aot_manifest, " << u.symbol_prefix << "__fakelua_aot_manifest_count},\n";
    }
    oss << R"GLUETAIL(        };
        std::vector<const void *> init_addrs;
        init_addrs.reserve(sizeof(kUnits) / sizeof(kUnits[0]));
        for (const auto &unit : kUnits) {
            (void) BindGeneratedCode(reinterpret_cast<void *>(unit.bind), s, JIT_GCC, unit.name);
            const uint64_t anon_seq = s->NextAnonFnSeq();
            for (unsigned i = 0; i < unit.manifest_count; ++i) {
                const auto &e = unit.manifest[i];
                const std::string vm_name = std::string_view(e.lua_name).starts_with("__fl_func_")
                                                  ? std::format("{}#{}", e.lua_name, anon_seq)
                                                  : std::string(e.lua_name);
                s->GetVM().RegisterFunction(VmFunction(vm_name, e.params_count, JIT_GCC,
                                                        const_cast<void *>(e.addr), JITHandlePtr{}, e.is_vararg != 0));
                if (std::strcmp(e.lua_name, "__fakelua_init") == 0) init_addrs.push_back(e.addr);
            }
        }
        if (!init_addrs.empty()) {
            State::ConstAllocScope const_alloc(s);
            for (const void *init_addr : init_addrs) {
                inter::DispatchCall(s, const_cast<void *>(init_addr), nullptr, 0, JIT_GCC);
            }
        }
        if (!HasEntryFunction(s, JIT_GCC, "main.init")) {
            std::fprintf(stderr, "aot: entry 'main.init' not found (script must define package \"main\" with function init)\n");
            return 1;
        }
        const int init_code = ReadAotEntryCode(s, "main.init");
        if (init_code != 0) {
            std::fprintf(stderr, "aot: init returned %d, exit\n", init_code);
            return init_code;
        }
        int exit_code = 0;
        if (HasEntryFunction(s, JIT_GCC, "main.update")) {
            while (!g_aot_exit_requested.load()) {
                const int update_code = ReadAotEntryCode(s, "main.update");
                if (update_code != 0) {
                    exit_code = update_code;
                    break;
                }
            }
        }
        if (exit_code == 0 && g_aot_exit_requested.load()) exit_code = g_aot_exit_code.load();
        if (HasEntryFunction(s, JIT_GCC, "main.fini")) {
            (void) ReadAotEntryCode(s, "main.fini");
        }
        return exit_code;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "aot: %s\n", e.what());
        return 1;
    }
}
)GLUETAIL";
    return oss.str();
}

int RunAot(State *s, const std::string &out_path, const std::vector<std::string> &files, const CompileConfig &cfg_base) {
    if (files.empty()) {
        std::fprintf(stderr, "flua --aot: no input script files provided\n");
        return 1;
    }
    const auto exe_dir = AotExeDir();
    const auto self_exe = AotSelfExePath();
    AotDeps deps;
    std::filesystem::path deps_root;
    std::filesystem::path sdk_extract;
    bool used_embedded_sdk = false;
    {
        const auto beside = exe_dir / "fakelua_aot_deps.txt";
        if (!exe_dir.empty() && AotLoadDeps(beside, deps)) {
            deps_root = exe_dir;
        } else {
            if (self_exe.empty()) {
                std::fprintf(stderr, "flua --aot: cannot resolve self exe for embedded sdk\n");
                return 1;
            }
            const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
            sdk_extract = std::filesystem::temp_directory_path() / ("fakelua_sdk_" + std::to_string(stamp));
            std::filesystem::path deps_path;
            if (!AotExtractEmbeddedSdk(self_exe, sdk_extract, deps_path) || !AotLoadDeps(deps_path, deps)) {
                std::fprintf(stderr,
                             "flua --aot: link deps not beside flua and no usable FLSDK001 trailer\n"
                             "  AOT needs a static build, or a flua with embedded link SDK (package.sh).\n");
                return 1;
            }
            deps_root = sdk_extract;
            used_embedded_sdk = true;
        }
        AotResolveDepsPaths(deps, deps_root);
    }

    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto work = std::filesystem::temp_directory_path() / ("fakelua_aot_" + std::to_string(stamp));
    std::error_code ec;
    std::filesystem::create_directories(work, ec);
    if (ec) {
        std::fprintf(stderr, "flua --aot: cannot create work dir %s: %s\n", work.string().c_str(), ec.message().c_str());
        return 1;
    }

    const bool multi = files.size() > 1;
    std::vector<AotUnitSpec> units;
    units.reserve(files.size());
    for (size_t i = 0; i < files.size(); ++i) {
        AotUnitSpec u;
        u.source_path = files[i];
        u.display_name = multi ? std::filesystem::path(files[i]).filename().string() : "<aot>";
        u.symbol_prefix = multi ? ("u" + std::to_string(i) + "_") : "";
        u.c_path = work / (multi ? ("prog_" + std::to_string(i) + ".c") : "prog.c");
        u.o_path = work / (multi ? ("prog_" + std::to_string(i) + ".o") : "prog.o");

        CompileConfig cfg = cfg_base;
        cfg.record_c_code = true;
        cfg.aot_mode = true;
        cfg.aot_symbol_prefix = u.symbol_prefix;
        DisableAllJit(cfg);
        CompileFile(s, u.source_path, cfg);
        const std::string code = GetLastGeneratedCCode(s);
        if (code.empty()) {
            std::fprintf(stderr, "flua --aot: no C code generated for %s\n", u.source_path.c_str());
            return 1;
        }
        std::ofstream ofs(u.c_path, std::ios::binary);
        ofs << code;
        if (!ofs) {
            std::fprintf(stderr, "flua --aot: cannot write %s\n", u.c_path.string().c_str());
            return 1;
        }
        units.push_back(std::move(u));
    }

    const auto glue_cpp = work / "glue.cpp";
    const auto glue_o = work / "glue.o";
    {
        std::ofstream ofs(glue_cpp, std::ios::binary);
        ofs << BuildAotGlueMain(units);
        if (!ofs) {
            std::fprintf(stderr, "flua --aot: cannot write %s\n", glue_cpp.string().c_str());
            return 1;
        }
    }

    const char *env_cc = std::getenv("FAKELUA_CC");
    const char *env_cxx = std::getenv("FAKELUA_CXX");
#if defined(__APPLE__)
    const std::string cc = env_cc && *env_cc ? env_cc : "clang";
    const std::string cxx = env_cxx && *env_cxx ? env_cxx : "clang++";
#else
    const std::string cc = env_cc && *env_cc ? env_cc : "gcc";
    const std::string cxx = env_cxx && *env_cxx ? env_cxx : "g++";
#endif
    const std::string opt = cfg_base.debug_mode ? "-O0" : "-O3";
    const std::string jit_def = std::string("-DFAKELUA_JIT_TYPE=") + std::to_string(static_cast<int>(JIT_GCC));
    const auto fail_keep = [&]() {
        std::fprintf(stderr, "flua --aot: work dir kept at %s\n", work.string().c_str());
        return 1;
    };
    for (const auto &u : units) {
        if (!AotRunCmd(cc + " " + opt + " " + jit_def + " -c " + AotQuote(u.c_path.string()) + " -o " + AotQuote(u.o_path.string()))) {
            return fail_keep();
        }
    }
    {
        std::string cmd = cxx + " " + opt + " -std=c++23";
        for (const auto &d: deps.defines) cmd += " -D" + d;
        for (const auto &d: deps.include_dirs) cmd += " -I" + AotQuote(d);
        cmd += " -c " + AotQuote(glue_cpp.string()) + " -o " + AotQuote(glue_o.string());
        if (!AotRunCmd(cmd)) return fail_keep();
    }
    {
        std::string cmd = cxx + " " + opt + " -pthread " + AotQuote(glue_o.string());
        for (const auto &u : units) cmd += " " + AotQuote(u.o_path.string());
#if !defined(__APPLE__)
        // 归档之间可能有循环引用（如 libevent ↔ OpenSSL），整组重扫一遍。
        cmd += " -Wl,--start-group";
#endif
        for (const auto &lib: deps.libraries) cmd += " " + AotQuote(lib);
#if !defined(__APPLE__)
        cmd += " -Wl,--end-group";
#endif
        for (const auto &flag: deps.libflags) cmd += " " + flag;
        cmd += " -o " + AotQuote(out_path);
        if (!AotRunCmd(cmd)) return fail_keep();
    }
    std::filesystem::remove_all(work, ec);
    if (!self_exe.empty()) {
        uint64_t ps = 0, po = 0;
        if (AotSdkTrailerInfo(self_exe, ps, po)) {
            if (!AotPropagateEmbeddedSdk(self_exe, out_path)) {
                std::fprintf(stderr, "flua --aot: wrote %s but failed to propagate embedded sdk\n", out_path.c_str());
                if (used_embedded_sdk && !sdk_extract.empty()) std::filesystem::remove_all(sdk_extract, ec);
                return 1;
            }
        }
    }
    if (used_embedded_sdk && !sdk_extract.empty()) std::filesystem::remove_all(sdk_extract, ec);
    std::fprintf(stderr, "flua --aot: wrote %s\n", out_path.c_str());
    return 0;
}

}// namespace

int main(int argc, char **argv) {
    gflags::SetUsageMessage("usage: ./flua <file.lua | dir/> [options]\n"
                            "\n"
                            "Fixed entry points, always package \"main\":\n"
                            "  package \"main\"\n"
                            "  function init() ... end      called once at startup\n"
                            "  function update() ... end    called every frame\n"
                            "  function fini() ... end      called once before exit\n"
                            "\n"
                            "update is called back-to-back; the script paces itself if it needs\n"
                            "to (os.sleep takes milliseconds). --once runs init + fini only.\n"
                            "--mode=kernel rejects floating-point literals and '/' at compile time.\n"
                            "The default profile is unchanged.\n"
                            "\n"
                            "Graceful exit, runs fini first:\n"
                            "  return a non-zero code from update\n"
                            "  call flua.set_exit(code) from Lua\n"
                            "\n"
                            "Signals are not handled by flua; install a handler in the application\n"
                            "if it needs to react to SIGINT/SIGTERM.\n");
    gflags::SetVersionString("0.0.1");
    gflags::ParseCommandLineFlags(&argc, (char ***) &argv, true);

    if (argc < 2) {
        std::cout << gflags::ProgramUsage() << std::endl;
        return 0;
    }

    StateConfig state_config;
    state_config.log_level = static_cast<LogLevel>(FLAGS_log_level);
    const FakeluaStateGuard guard{state_config};
    const auto s = guard.GetState();
    // 脚本路径在 argv[1]，其后为程序启动参数（供 os.argv / os.args / flua.args）。
    {
        std::vector<std::string> program_args;
        for (int i = 2; i < argc; ++i) {
            program_args.emplace_back(argv[i]);
        }
        SetProgramArgs(s, std::move(program_args));
    }

    // Lua convention: an uncaught runtime error prints the message and exits
    // with code 1, instead of letting the C++ exception escape into libc++abi
    // and abort the process (exit code 134, FakeLua Phase16 Bug 4).
    // No signal handling here on purpose: catching SIGINT/SIGTERM and deciding
    // what to do with them is the application's business, not the host's.
    try {
        if (!FLAGS_aot_out.empty()) {
            CompileConfig cfg;
            cfg.debug_mode = FLAGS_debug;
            if (FLAGS_mode == "kernel") {
                cfg.mode = CompileMode::Kernel;
            } else if (FLAGS_mode != "default") {
                std::fprintf(stderr, "flua: invalid --mode=%s (expected default or kernel)\n", FLAGS_mode.c_str());
                return 1;
            }
            std::vector<std::string> files;
            for (int i = 1; i < argc; ++i) {
                auto part = CollectLuaFiles(argv[i]);
                files.insert(files.end(), part.begin(), part.end());
            }
            return RunAot(s, FLAGS_aot_out, files, cfg);
        }
        RegisterExitApi(s);

        if (FLAGS_jit_type < 0 || FLAGS_jit_type >= static_cast<int>(JIT_MAX) || !JitHostBackend(static_cast<JITType>(FLAGS_jit_type))) {
            std::cerr << "flua: invalid or unavailable --jit_type=" << FLAGS_jit_type << " (expected 0=TCC, 1=GCC, 2=INTERP"
#if defined(FAKELUA_ENABLE_LLVM)
                      << ", 4=LLVM"
#endif
                      << ")" << std::endl;
            return 1;
        }
        CompileConfig cfg;
        cfg.debug_mode = FLAGS_debug;
        if (FLAGS_mode == "kernel") {
            cfg.mode = CompileMode::Kernel;
        } else if (FLAGS_mode != "default") {
            std::cerr << "flua: invalid --mode=" << FLAGS_mode << " (expected default or kernel)" << std::endl;
            return 1;
        }
        // 只编译并初始化实际选中的那一个后端，避免 __fakelua_init 在多个后端重复执行副作用。
        const auto chosen = static_cast<JITType>(FLAGS_jit_type);
        for (int i = 0; i < JIT_MAX; ++i) {
            cfg.disable_jit[i] = (i != static_cast<int>(chosen));
        }
        for (const auto &file: CollectLuaFiles(argv[1])) {
            CompileFile(s, file, cfg);
        }

        return RunLifecycle(s, static_cast<JITType>(FLAGS_jit_type));
    } catch (const std::exception &e) {
        std::cerr << "flua: " << e.what() << std::endl;
        return 1;
    }
}
