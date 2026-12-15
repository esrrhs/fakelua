#pragma once

// UTF-8 file/env/process helpers via Boost.Nowide.
// On Windows this uses the wide APIs; on POSIX it is a passthrough.
// Lua names stay the same — only the C++ path is replaced.
//
// 无 Boost 的构建（minimal）：POSIX 本就是透传，直接走 std；
// Windows 下走 std 窄字符 API（UTF-8 路径会按系统 ANSI 代码页解释，
// 这是 minimal 构建的已知降级，完整构建仍走 Boost.Nowide）。

#include <mutex>

#if defined(_WIN32) && __has_include(<boost/nowide/fstream.hpp>)
#include <boost/nowide/cstdio.hpp>
#include <boost/nowide/cstdlib.hpp>
#include <boost/nowide/filesystem.hpp>
#include <boost/nowide/fstream.hpp>

namespace fakelua::utf8_io {

inline void Init() {
    static std::once_flag once;
    std::call_once(once, []() { boost::nowide::nowide_filesystem(); });
}

inline FILE *Fopen(const char *path, const char *mode) {
    return boost::nowide::fopen(path, mode);
}

inline int System(const char *cmd) {
    return boost::nowide::system(cmd);
}

inline const char *Getenv(const char *name) {
    return boost::nowide::getenv(name);
}

using ifstream = boost::nowide::ifstream;
using ofstream = boost::nowide::ofstream;

}// namespace fakelua::utf8_io

#else

#include <cstdio>
#include <cstdlib>
#include <fstream>

namespace fakelua::utf8_io {

inline void Init() {
}

inline FILE *Fopen(const char *path, const char *mode) {
    return std::fopen(path, mode);
}

inline int System(const char *cmd) {
    return std::system(cmd);
}

inline const char *Getenv(const char *name) {
    return std::getenv(name);
}

using ifstream = std::ifstream;
using ofstream = std::ofstream;

}// namespace fakelua::utf8_io

#endif
