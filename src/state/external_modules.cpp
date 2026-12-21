// 外部模块动态加载实现。模块表由构建期生成（generated_ext/external_modules.inc）：
// 每行一条 { 模块名, 动态库文件名, 注册入口符号 }，未启用动态模式时只有一行哨兵。

#define _GNU_SOURCE 1

#include "state/external_modules.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "fakelua.h"
#include "state/state.h"
#include "util/logging.h"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#elif defined(__EMSCRIPTEN__)
// No dlopen/dladdr based external native modules in the browser sandbox;
// only access() for path checks is still used below.
#include <unistd.h>
#else
#include <dlfcn.h>
#include <limits.h>
#include <unistd.h>
#endif

namespace fakelua {
namespace {

struct ExternalModuleSpec {
    const char *module;
    const char *library;
    const char *entry;
};

const ExternalModuleSpec kExternalModules[] = {
#include "external_modules.inc"
};

// 本 State 已加载的模块名与已初始化（调过插件级 init/清理登记）的动态库路径。
struct ExternalModulesLoaded {
    std::unordered_set<std::string> modules;
    std::unordered_set<std::string> initialized_libraries;
};

using ModuleEntryFn = void (*)(State *);
using LibraryHandle = void *;

LibraryHandle OpenLibrary(const std::string &path, std::string &error) {
#if defined(_WIN32)
    HMODULE h = LoadLibraryA(path.c_str());
    if (!h) {
        error = "LoadLibrary failed with win32 error " + std::to_string(GetLastError());
        return nullptr;
    }
    return static_cast<LibraryHandle>(h);
#elif defined(__EMSCRIPTEN__)
    (void) path;
    error = "dynamic native modules are not supported on WebAssembly";
    return nullptr;
#else
    dlerror();
    void *h = dlopen(path.c_str(), RTLD_NOW | RTLD_GLOBAL);
    if (!h) {
        const char *e = dlerror();
        error = e ? e : "dlopen failed";
        return nullptr;
    }
    return h;
#endif
}

ModuleEntryFn LookupEntry(LibraryHandle handle, const char *symbol) {
#if defined(_WIN32)
    return reinterpret_cast<ModuleEntryFn>(GetProcAddress(static_cast<HMODULE>(handle), symbol));
#elif defined(__EMSCRIPTEN__)
    (void) handle;
    (void) symbol;
    return nullptr;
#else
    return reinterpret_cast<ModuleEntryFn>(dlsym(handle, symbol));
#endif
}

std::string ExeDirectory() {
#if defined(_WIN32)
    char buf[MAX_PATH];
    DWORD n = GetModuleFileNameA(nullptr, buf, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return {};
    std::string path(buf, n);
    const size_t pos = path.find_last_of("\\/");
    return pos == std::string::npos ? std::string() : path.substr(0, pos);
#elif defined(__EMSCRIPTEN__)
    return {};
#else
    Dl_info info{};
    if (dladdr(reinterpret_cast<void *>(&LoadExternalModules), &info) && info.dli_fname) {
        std::string path(info.dli_fname);
        const size_t pos = path.find_last_of('/');
        return pos == std::string::npos ? std::string() : path.substr(0, pos);
    }
    return {};
#endif
}

std::vector<std::string> SplitPaths(const std::string &value) {
    std::vector<std::string> out;
#if defined(_WIN32)
    const char sep = ';';
#else
    const char sep = ':';
#endif
    size_t begin = 0;
    while (begin <= value.size()) {
        const size_t pos = value.find(sep, begin);
        std::string part = value.substr(begin, pos == std::string::npos ? std::string::npos : pos - begin);
        if (!part.empty()) out.push_back(part);
        if (pos == std::string::npos) break;
        begin = pos + 1;
    }
    return out;
}

bool FileReadable(const std::string &path) {
#if defined(_WIN32)
    return GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES;
#else
    return access(path.c_str(), R_OK) == 0;
#endif
}

std::string JoinPath(const std::string &dir, const std::string &file) {
    if (dir.empty()) return file;
    if (dir.back() == '/' || dir.back() == '\\') return dir + file;
    return dir + "/" + file;
}

// 依次尝试：配置目录、环境变量目录、exe 目录三处（同级、lib/、../lib/）、裸文件名（系统搜索）。
std::string FindLibrary(const std::string &library, const StateConfig &config) {
    std::vector<std::string> dirs = config.external_module_dirs;
    const char *env = std::getenv("FAKELUA_MODULE_PATH");
    if (env) {
        auto from_env = SplitPaths(env);
        dirs.insert(dirs.end(), from_env.begin(), from_env.end());
    }
    const std::string exe_dir = ExeDirectory();
    std::vector<std::string> candidates;
    auto try_dir = [&](const std::string &dir) {
        if (!dir.empty()) candidates.push_back(JoinPath(dir, library));
    };
    for (const std::string &dir : dirs) try_dir(dir);
    if (!exe_dir.empty()) {
        try_dir(exe_dir);
        try_dir(JoinPath(exe_dir, "lib"));
        try_dir(JoinPath(exe_dir, "..\\lib"));
        try_dir(JoinPath(exe_dir, "../lib"));
    }
    for (const std::string &candidate : candidates) {
        if (FileReadable(candidate)) return candidate;
    }
    return library; // 裸文件名：交给 dlopen/LoadLibrary 的系统搜索路径
}

LibraryHandle &CachedHandle(const std::string &path) {
    static std::unordered_map<std::string, LibraryHandle> handles;
    return handles[path];
}

struct ExternalModuleSkip {};

[[noreturn]] void Fail(State *s, const StateConfig &config, const std::string &message) {
    if (config.strict_external_modules) {
        throw std::runtime_error(message);
    }
    LOG_WARN(s, "external-module", "{}", message);
    throw ExternalModuleSkip{};
}

} // namespace

bool LoadExternalModules(State *s, const StateConfig &config) {
    if (!s) return true;
    ExternalModulesLoaded &loaded = s->GetModuleState<ExternalModulesLoaded>();
    const std::unordered_set<std::string> wanted(config.external_modules.begin(), config.external_modules.end());
    bool all_loaded = true;
    for (const ExternalModuleSpec &spec : kExternalModules) {
        if (!spec.module[0]) continue; // 未启用动态模式时的哨兵行
        const std::string module(spec.module);
        if (!wanted.empty() && !wanted.count(module)) continue;
        if (loaded.modules.count(module)) continue;
        const std::string library(spec.library);
        try {
            const std::string path = FindLibrary(library, config);
            LibraryHandle &handle = CachedHandle(path);
            if (!handle) {
                std::string error;
                handle = OpenLibrary(path, error);
                if (!handle) {
                    Fail(s, config, "external module '" + module + "': cannot load '" + path + "': " + error);
                }
            }
            if (!loaded.initialized_libraries.count(path)) {
                loaded.initialized_libraries.insert(path);
                if (ModuleEntryFn init = LookupEntry(handle, "fakelua_plugin_init")) {
                    init(s);
                }
                if (ModuleEntryFn cleanup = LookupEntry(handle, "fakelua_on_state_deleted")) {
                    s->AddStateCleanupCallback([cleanup](State *state) { cleanup(state); });
                }
            }
            ModuleEntryFn entry = LookupEntry(handle, spec.entry);
            if (!entry) {
                Fail(s, config, "external module '" + module + "': entry '" + spec.entry + "' not found in '" + path + "'");
            }
            entry(s);
            loaded.modules.insert(module);
        } catch (const ExternalModuleSkip &) {
            all_loaded = false;
        }
    }
    return all_loaded;
}

}// namespace fakelua
