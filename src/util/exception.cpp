#include "common.h"

// 栈回溯回退：
// 1) Boost.Stacktrace（静态嵌入完整构建，FAKELUA_WITH_BOOST）
// 2) execinfo backtrace（动态核心 minimal，无额外库依赖）
// 3) 只输出 "stacktrace:" 头
// 不用 std::stacktrace：GCC 实现依赖 libstdc++exp，会破坏 package/AOT 的
// minimal 核心清单（只允许 libfakelua.a + libtcc.a）。
#if defined(FAKELUA_WITH_BOOST) || defined(FAKELUA_HAS_BOOST_STACKTRACE)
#include <boost/stacktrace.hpp>
#define FAKELUA_EXCEPTION_BOOST_STACKTRACE 1
#elif defined(__has_include)
#if __has_include(<execinfo.h>)
#include <execinfo.h>
#include <cstdlib>
#define FAKELUA_EXCEPTION_EXECINFO 1
#endif
#endif

namespace fakelua {

std::string CaptureStacktrace() {
    std::string ret;
    ret.reserve(1024);
    ret += "stacktrace:\n";
#if defined(FAKELUA_EXCEPTION_BOOST_STACKTRACE)
    ret += boost::stacktrace::to_string(boost::stacktrace::stacktrace());
#elif defined(FAKELUA_EXCEPTION_EXECINFO)
    void *frames[64];
    const int n = ::backtrace(frames, 64);
    if (n > 0) {
        char **syms = ::backtrace_symbols(frames, n);
        for (int i = 0; i < n; ++i) {
            ret += " ";
            ret += std::to_string(i);
            ret += "# ";
            ret += (syms && syms[i]) ? syms[i] : "?";
            ret += "\n";
        }
        std::free(syms);
    }
#endif
    return ret;
}
FakeluaException::FakeluaException(Parts parts) : std::runtime_error(""), parts_(std::move(parts)) {
    Rebuild();
}

void FakeluaException::Rebuild() {
    text_ = "fakelua error: " + parts_.msg;
    if (!parts_.loc.empty()) {
        text_ += " at " + parts_.loc;
    }
    if (!parts_.lua_stack.empty()) {
        text_ += "\n" + parts_.lua_stack;
    }
    if (!parts_.stack.empty()) {
        text_ += "\n" + parts_.stack;
    }
}

void FakeluaException::SetLoc(const std::string &loc) {
    if (loc.empty() || HasLoc()) {
        return;
    }
    parts_.loc = loc;
    Rebuild();
}

void FakeluaException::SetLuaStack(const std::string &lua_stack) {
    if (lua_stack.empty() || !parts_.lua_stack.empty()) {
        return;
    }
    parts_.lua_stack = lua_stack;
    Rebuild();
}

std::string LogFakeluaError(const std::string &msg, const std::string &loc, const std::string &stack) {
    const std::string head = "fakelua error: " + msg + (loc.empty() ? "" : " at " + loc);
    LOG_ERROR(nullptr, "engine", "{}\n{}", head, stack);
    return head + "\n" + stack;
}

std::string BuildFakeluaErrorMessage(const std::string &msg) {
    return BuildFakeluaErrorMessage(msg, {});
}

std::string BuildFakeluaErrorMessage(const std::string &msg, const std::string &loc) {
    return LogFakeluaError(msg, loc, CaptureStacktrace());
}

[[noreturn]] void ThrowFakeluaException(const std::string &msg) {
    ThrowFakeluaExceptionAt(msg, {});
}

[[noreturn]] void ThrowFakeluaExceptionAt(const std::string &msg, const std::string &loc, const std::string &lua_stack) {
    const auto stack = CaptureStacktrace();
    std::string logged = stack;
    if (!lua_stack.empty()) {
        logged = lua_stack;
        if (logged.back() != '\n') {
            logged += '\n';
        }
        logged += stack;
    }
    LogFakeluaError(msg, loc, logged);
    throw FakeluaException(FakeluaException::Parts{msg, loc, stack, lua_stack});
}

}// namespace fakelua
