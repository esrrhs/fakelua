#include "native/os/native_os.h"
#include "native/native_common.h"
#include "native/object/native_object.h"
#include "native/string/native_string.h"
#include "native/table/native_table.h"
#include "util/utf8_io.h"
#include "var/var.h"
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <limits>
#include <random>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace fakelua::os {

using string::GetStringArgView;
using table::TableHelper;
namespace fs = std::filesystem;

// Helper: extract int64 from CVar arg, return default if not numeric
static int64_t GetIntArg(State *state, CVar *args, int n, int index, int64_t default_val) {
    if (index >= n) return default_val;
    CVar a = inter::GetNativeArg(state, args, n, index);
    return inter::CVarToInteger(a, default_val);
}

// boost::filesystem::unique_path 的替代：把 model 里的每个 '%' 换成随机十六进制数字。
// std::filesystem 没有 unique_path（MinGW 的 libstdc++ 也没有），只能手写。
#ifdef _WIN32
static fs::path UniquePathModel(const std::string &model) {
    thread_local std::mt19937_64 rng([] {
        std::random_device rd;
        uint64_t seed = (static_cast<uint64_t>(rd()) << 32) ^ static_cast<uint64_t>(rd());
        seed ^= static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
        return seed;
    }());
    std::string out = model;
    for (char &c: out) {
        if (c == '%') {
            const unsigned v = static_cast<unsigned>(rng() % 16);
            c = v < 10 ? static_cast<char>('0' + v) : static_cast<char>('a' + (v - 10));
        }
    }
    return fs::path(out);
}
#endif

static fs::path PathArg(State *state, CVar *args, int n, int index, const char *fname) {
    if (index >= n) ThrowBadArgument(index + 1, fname, "string expected");
    CVar a = inter::GetNativeArg(state, args, n, index);
    CheckStringArg(a, index + 1, fname);
    std::string tmp;
    return fs::path(std::string(GetStringArgView(a, tmp)));
}

static CVar BoolOrNil(State *state, bool ok) {
    if (ok) return inter::NativeToFakeluaBool(state, true);
    return inter::NativeToFakeluaNil(state);
}

// Helper: build a 3-value shell result (status, how, code)
static CVar MakeShellResult(State *state, CVar status, const char *how, int code) {
    CVar multi = inter::AllocMultiCVar(state, 3);
    inter::SetMultiCVarElement(multi, 0, status);
    inter::SetMultiCVarElement(multi, 1, inter::NativeToFakeluaCstr(state, how));
    inter::SetMultiCVarElement(multi, 2, inter::NativeToFakeluaInt(state, code));
    return multi;
}

void RegisterOsLibraryApi(State *s) {
    if (!s) return;

    // os.clock()
    RegisterNativeFunction(s, "os.clock", 0, false, [](State *state, CVar *args, int n) -> CVar {
        double elapsed = static_cast<double>(std::clock()) / static_cast<double>(CLOCKS_PER_SEC);
        return inter::NativeToFakeluaFloat(state, elapsed);
    });

    // os.date([format[, time]]])
    // Standard Lua: format = luaL_optstring(L, 1, "%c"); time = luaL_opt(L, checktime, 2, time(NULL));
    // format must be string (or number, coerced) or nil/absent; anything else (bool/table) errors.
    // time must be number (or numeric string, coerced) or nil/absent; anything else errors.
    RegisterNativeFunction(s, "os.date", 0, true, [](State *state, CVar *args, int n) -> CVar {
        std::time_t t_val = 0;
        bool has_time = false;
        std::string_view fmt = "%c";
        std::string temp_fmt;

        if (n >= 1) {
            CVar a0 = inter::GetNativeArg(state, args, n, 0);
            if (a0.type_ != static_cast<int>(VarType::Nil)) {
                // fakelua 扩展：os.date 的第一个参数可以是 string（格式）或 number/string（时间戳）
                // 标准 Lua 5.3 只接受 string，但 fakelua 支持 number 和 numeric string
                if (a0.type_ == static_cast<int>(VarType::Int) || a0.type_ == static_cast<int>(VarType::Float)) {
                    // 数字时间戳：os.date(1700000000)
                    t_val = static_cast<std::time_t>(inter::CVarToInteger(a0, 0));
                    has_time = true;
                } else if (a0.type_ == static_cast<int>(VarType::String) || a0.type_ == static_cast<int>(VarType::StringId)) {
                    // 字符串：可能是格式或时间戳
                    std::string temp_fmt_str;
                    std::string_view sv = GetStringArgView(a0, temp_fmt_str);
                    // 尝试解析为数字时间戳
                    try {
                        size_t pos = 0;
                        int64_t ts = std::stoll(std::string(sv), &pos, 10);
                        if (pos == sv.size()) {
                            // 纯数字字符串，视为时间戳
                            t_val = static_cast<std::time_t>(ts);
                            has_time = true;
                        } else {
                            // 非纯数字，视为格式
                            fmt = sv;
                        }
                    } catch (...) {
                        fmt = sv;
                    }
                } else {
                    ThrowFakeluaException("bad argument #1 to 'os.date' (string expected)");
                }
            }
        }

        if (n >= 2) {
            CVar a1 = inter::GetNativeArg(state, args, n, 1);
            if (a1.type_ != static_cast<int>(VarType::Nil)) {
                // 标准 Lua：os.date 的 time 参数必须是 number，String/Bool/Table 不合法
                CheckNumberArg(a1, 2, "os.date");
                t_val = static_cast<std::time_t>(inter::CVarToInteger(a1, 0));
                has_time = true;
            }
        }

        // Check for ! prefix (UTC)
        bool use_utc = false;
        if (fmt.size() >= 1 && fmt[0] == '!') {
            use_utc = true;
            fmt.remove_prefix(1);
        }

        // Get current time if not provided
        if (!has_time) {
            t_val = std::time(nullptr);
        }

        // Convert to tm
        std::tm tm_buf{};
        bool tm_ok = false;
#if defined(_WIN32)
        if (use_utc) {
            tm_ok = (gmtime_s(&tm_buf, &t_val) == 0);
        } else {
            tm_ok = (localtime_s(&tm_buf, &t_val) == 0);
        }
#else
        if (use_utc) {
            tm_ok = (gmtime_r(&t_val, &tm_buf) != nullptr);
        } else {
            tm_ok = (localtime_r(&t_val, &tm_buf) != nullptr);
        }
#endif
        if (!tm_ok) {
            ThrowFakeluaException("date result cannot be represented in this installation");
        }

        // "*t" format: return a table with date fields
        if (fmt == "*t") {
            CVar tbl_cvar = TableHelper::CreateTable(state);
            TableHelper::SetTableStrId(state, tbl_cvar, "year", inter::NativeToFakeluaInt(state, static_cast<int64_t>(tm_buf.tm_year) + 1900));
            TableHelper::SetTableStrId(state, tbl_cvar, "month", inter::NativeToFakeluaInt(state, static_cast<int64_t>(tm_buf.tm_mon) + 1));
            TableHelper::SetTableStrId(state, tbl_cvar, "day", inter::NativeToFakeluaInt(state, tm_buf.tm_mday));
            TableHelper::SetTableStrId(state, tbl_cvar, "hour", inter::NativeToFakeluaInt(state, tm_buf.tm_hour));
            TableHelper::SetTableStrId(state, tbl_cvar, "min", inter::NativeToFakeluaInt(state, tm_buf.tm_min));
            TableHelper::SetTableStrId(state, tbl_cvar, "sec", inter::NativeToFakeluaInt(state, tm_buf.tm_sec));
            TableHelper::SetTableStrId(state, tbl_cvar, "wday", inter::NativeToFakeluaInt(state, static_cast<int64_t>(tm_buf.tm_wday) + 1));
            TableHelper::SetTableStrId(state, tbl_cvar, "yday", inter::NativeToFakeluaInt(state, static_cast<int64_t>(tm_buf.tm_yday) + 1));
            TableHelper::SetTableStrId(state, tbl_cvar, "isdst", inter::NativeToFakeluaBool(state, tm_buf.tm_isdst > 0));
            return tbl_cvar;
        }

        if (fmt.empty()) {
            return inter::NativeToFakeluaStringView(state, "");
        }

        // Validate strftime conversion specifiers (matches Lua's L_STRFTIMEOPTIONS)
        // so invalid specifiers raise a Lua error instead of triggering Windows UCRT abort().
        constexpr std::string_view kValidSingleSpec = "aAbBcCdDeFgGhHIjmMnprRStTuUVwWxXyYzZ%";
#if !defined(_WIN32)
        constexpr std::string_view kValidESpec = "cCxXyY";
        constexpr std::string_view kValidOSpec = "deHImMSuUVwWy";
#endif
        for (size_t i = 0; i < fmt.size(); ++i) {
            if (fmt[i] != '%') continue;
            if (i + 1 >= fmt.size()) {
                ThrowFakeluaException("invalid conversion specifier '%'");
            }
            char spec = fmt[++i];
            if (kValidSingleSpec.find(spec) != std::string_view::npos) {
                continue;
            }
#if !defined(_WIN32)
            if ((spec == 'E' || spec == 'O') && i + 1 < fmt.size()) {
                char sub = fmt[++i];
                const std::string_view allowed = (spec == 'E') ? kValidESpec : kValidOSpec;
                if (allowed.find(sub) != std::string_view::npos) {
                    continue;
                }
                ThrowFakeluaException(std::string("invalid conversion specifier '%") + spec + sub + "'");
            }
#endif
            ThrowFakeluaException(std::string("invalid conversion specifier '%") + spec + "'");
        }

        // Format
        std::string fmt_s(fmt);
        std::vector<char> buf(256);
        for (;;) {
            size_t n = std::strftime(buf.data(), buf.size(), fmt_s.c_str(), &tm_buf);
            if (n > 0) {
                return inter::NativeToFakeluaStringView(state, std::string_view(buf.data(), n));
            }
            if (buf.size() >= 65536) {
                return inter::NativeToFakeluaStringView(state, "");
            }
            buf.resize(buf.size() * 2);
        }
    });

    // os.difftime(t2, t1)
    RegisterNativeFunction(s, "os.difftime", 2, false, [](State *state, CVar *args, int n) -> CVar {
        CVar a0 = inter::GetNativeArg(state, args, n, 0);
        CVar a1 = inter::GetNativeArg(state, args, n, 1);
        // fakelua 扩展：os.difftime 接受 number 或 numeric string
        CheckNumberArg(a0, 1, "os.difftime");
        CheckNumberArg(a1, 2, "os.difftime");
        int64_t t2 = inter::CVarToInteger(a0, 0);
        int64_t t1 = inter::CVarToInteger(a1, 0);
        double diff = static_cast<double>(t2) - static_cast<double>(t1);
        return inter::NativeToFakeluaFloat(state, diff);
    });

    // os.execute([command])
    RegisterNativeFunction(s, "os.execute", 0, true, [](State *state, CVar *args, int n) -> CVar {
        if (n < 1) {
            // No command: check if shell is available
            return MakeShellResult(state, inter::NativeToFakeluaBool(state, true), "exit", 0);
        }
        CVar a0 = inter::GetNativeArg(state, args, n, 0);
        if (a0.type_ == static_cast<int>(VarType::Nil)) {
            return MakeShellResult(state, inter::NativeToFakeluaBool(state, true), "exit", 0);
        }
        CheckStringArg(a0, 1, "os.execute");
        std::string s_cmd;
        std::string_view cmd_sv = GetStringArgView(a0, s_cmd);
        if (cmd_sv.empty()) {
            return MakeShellResult(state, inter::NativeToFakeluaBool(state, true), "exit", 0);
        }
        int ret = utf8_io::System(std::string(cmd_sv).c_str());
#if defined(_WIN32)
        if (ret == 0) {
            return MakeShellResult(state, inter::NativeToFakeluaBool(state, true), "exit", 0);
        }
        // Return (nil, "exit", code)
        return MakeShellResult(state, inter::NativeToFakeluaNil(state), "exit", ret);
#else
        if (ret == -1) {
            // Failed to spawn shell
            return MakeShellResult(state, inter::NativeToFakeluaNil(state), "error", errno);
        }
        if (WIFEXITED(ret)) {
            int code = WEXITSTATUS(ret);
            if (code == 0) {
                return MakeShellResult(state, inter::NativeToFakeluaBool(state, true), "exit", 0);
            }
            return MakeShellResult(state, inter::NativeToFakeluaNil(state), "exit", code);
        }
        if (WIFSIGNALED(ret)) {
            int sig = WTERMSIG(ret);
            return MakeShellResult(state, inter::NativeToFakeluaNil(state), "signal", sig);
        }
        // Fallback
        return MakeShellResult(state, inter::NativeToFakeluaNil(state), "exit", ret);
#endif
    });

    // os.exit([code[, close]])
    RegisterNativeFunction(s, "os.exit", 0, true, [](State *state, CVar *args, int n) -> CVar {
        int code = 0;
        if (n >= 1) {
            CVar a0 = inter::GetNativeArg(state, args, n, 0);
            if (a0.type_ == static_cast<int>(VarType::Bool)) {
                code = a0.data_.b ? 0 : 1;
            } else if (a0.type_ == static_cast<int>(VarType::Nil)) {
                code = 0;
            } else if (a0.type_ == static_cast<int>(VarType::Int)) {
                code = static_cast<int>(a0.data_.i);
            } else if (a0.type_ == static_cast<int>(VarType::Float)) {
                int64_t iv = 0;
                if (!DoubleFitsInt64(a0.data_.f, &iv)) {
                    ThrowFakeluaException("bad argument #1 to 'os.exit' (number has no integer representation)");
                }
                code = static_cast<int>(iv);
            } else {
                // 标准 Lua：os.exit 的 code 参数必须是 number（或 nil/true/false），String 不合法
                ThrowFakeluaException("bad argument #1 to 'os.exit' (number expected)");
            }
        }
        std::exit(code);
        // unreachable
    });

    // os.getenv(varname)
    RegisterNativeFunction(s, "os.getenv", 1, false, [](State *state, CVar *args, int n) -> CVar {
        CVar a0 = inter::GetNativeArg(state, args, n, 0);
        // fakelua 扩展：os.getenv 接受 string 或 number（转换为 string）
        std::string s_var;
        std::string_view varname;
        if (a0.type_ == static_cast<int>(VarType::Int) || a0.type_ == static_cast<int>(VarType::Float)) {
            s_var = std::to_string(inter::CVarToInteger(a0, 0));
            varname = s_var;
        } else if (a0.type_ == static_cast<int>(VarType::String) || a0.type_ == static_cast<int>(VarType::StringId)) {
            varname = GetStringArgView(a0, s_var);
        } else {
            ThrowFakeluaException("bad argument #1 to 'os.getenv' (string expected)");
        }
        if (varname.empty()) {
            return inter::NativeToFakeluaNil(state);
        }
        const char *val = utf8_io::Getenv(std::string(varname).c_str());
        if (val) {
            return inter::NativeToFakeluaStringView(state, std::string_view(val));
        }
        return inter::NativeToFakeluaNil(state);
    });

    // os.remove(filename) — Boost.Filesystem；成功 true，失败/不存在 nil（与 Lua 一致）
    RegisterNativeFunction(s, "os.remove", 1, false, [](State *state, CVar *args, int n) -> CVar {
        CVar a0 = inter::GetNativeArg(state, args, n, 0);
        CheckStringArg(a0, 1, "os.remove");
        std::string s_fn;
        std::string_view filename = GetStringArgView(a0, s_fn);
        if (filename.empty()) {
            return inter::NativeToFakeluaNil(state);
        }
        std::error_code ec;
        bool removed = fs::remove(fs::path(std::string(filename)), ec);
        return BoolOrNil(state, removed && !ec);
    });

    // os.rename(oldname, newname)
    RegisterNativeFunction(s, "os.rename", 2, false, [](State *state, CVar *args, int n) -> CVar {
        CVar a0 = inter::GetNativeArg(state, args, n, 0);
        CVar a1 = inter::GetNativeArg(state, args, n, 1);
        CheckStringArg(a0, 1, "os.rename");
        CheckStringArg(a1, 2, "os.rename");
        std::string s_old, s_new;
        std::string_view oldname = GetStringArgView(a0, s_old);
        std::string_view newname = GetStringArgView(a1, s_new);
        if (oldname.empty() || newname.empty()) {
            return inter::NativeToFakeluaNil(state);
        }
        std::error_code ec;
        fs::rename(fs::path(std::string(oldname)), fs::path(std::string(newname)), ec);
        return BoolOrNil(state, !ec);
    });


    // os.setlocale(locale[, category])
    // Standard Lua: category = luaL_checkoption(L, 2, "all", catnames), locale = luaL_optstring(L, 1, NULL).
    // nil / omitted queries (setlocale(category, NULL)). Empty string is a real locale
    // argument: setlocale(category, "") installs the locale from the environment.
    RegisterNativeFunction(s, "os.setlocale", 1, true, [](State *state, CVar *args, int n) -> CVar {
        bool query = true;
        std::string locale_storage;
        if (n >= 1) {
            CVar a0 = inter::GetNativeArg(state, args, n, 0);
            if (a0.type_ != static_cast<int>(VarType::Nil)) {
                CheckStringArg(a0, 1, "os.setlocale");
                std::string temp;
                locale_storage.assign(GetStringArgView(a0, temp));
                query = false;
            }
        }

        int category = LC_ALL;
        if (n >= 2) {
            CVar a1 = inter::GetNativeArg(state, args, n, 1);
            if (a1.type_ != static_cast<int>(VarType::Nil)) {
                CheckStringArg(a1, 2, "os.setlocale");
                std::string s_cat;
                std::string_view cat = GetStringArgView(a1, s_cat);
                if (cat == "all") category = LC_ALL;
                else if (cat == "collate")
                    category = LC_COLLATE;
                else if (cat == "ctype")
                    category = LC_CTYPE;
                else if (cat == "monetary")
                    category = LC_MONETARY;
                else if (cat == "numeric")
                    category = LC_NUMERIC;
                else if (cat == "time")
                    category = LC_TIME;
                else {
                    std::string msg = "bad argument #2 to 'os.setlocale' (invalid option '" + std::string(cat) + "')";
                    ThrowFakeluaException(msg.c_str());
                }
            }
        }

        const char *result = query ? std::setlocale(category, nullptr) : std::setlocale(category, locale_storage.c_str());
        if (result) {
            return inter::NativeToFakeluaStringView(state, std::string_view(result));
        }
        return inter::NativeToFakeluaNil(state);
    });

    // os.time([table])
    RegisterNativeFunction(s, "os.time", 0, true, [](State *state, CVar *args, int n) -> CVar {
        if (n < 1) {
            // No args: return current time
            std::time_t now = std::time(nullptr);
            return inter::NativeToFakeluaInt(state, static_cast<int64_t>(now));
        }
        CVar tbl = inter::GetNativeArg(state, args, n, 0);
        if (tbl.type_ == static_cast<int>(VarType::Nil)) {
            std::time_t now = std::time(nullptr);
            return inter::NativeToFakeluaInt(state, static_cast<int64_t>(now));
        }
        if (tbl.type_ != static_cast<int>(VarType::Table) || !tbl.data_.t) {
            ThrowFakeluaException("bad argument #1 to 'os.time' (table expected)");
        }

        // 必须走完整表查找。rehash 后 quick_data_ 仍留着旧副本，只扫它会读到过期 year。
        auto get_field = [&](const char *key_name, int64_t default_val) -> int64_t {
            CVar val = TableHelper::GetTableStrId(state, tbl, key_name);
            return inter::CVarToInteger(val, default_val);
        };

        auto fits_tm_int = [](int64_t v) -> bool { return v >= std::numeric_limits<int>::min() && v <= std::numeric_limits<int>::max(); };

        int64_t year = get_field("year", 1900);
        int64_t month = get_field("month", 1);
        int64_t day = get_field("day", 1);
        int64_t hour = get_field("hour", 12);
        int64_t minute = get_field("min", 0);
        int64_t sec = get_field("sec", 0);
        int64_t isdst = get_field("isdst", -1);
        // year-1900 / month-1 必须能放进 tm 的 int 字段，否则有符号减法本身是 UB
        if (year < static_cast<int64_t>(std::numeric_limits<int>::min()) + 1900 || year > static_cast<int64_t>(std::numeric_limits<int>::max()) + 1900 ||
            month < static_cast<int64_t>(std::numeric_limits<int>::min()) + 1 || month > std::numeric_limits<int>::max() || !fits_tm_int(day) || !fits_tm_int(hour) || !fits_tm_int(minute) ||
            !fits_tm_int(sec) || !fits_tm_int(isdst)) {
            return inter::NativeToFakeluaNil(state);
        }

        std::tm tm_buf{};
        tm_buf.tm_year = static_cast<int>(year - 1900);
        tm_buf.tm_mon = static_cast<int>(month - 1);
        tm_buf.tm_mday = static_cast<int>(day);
        tm_buf.tm_hour = static_cast<int>(hour);
        tm_buf.tm_min = static_cast<int>(minute);
        tm_buf.tm_sec = static_cast<int>(sec);
        tm_buf.tm_isdst = static_cast<int>(isdst);

        std::time_t t = std::mktime(&tm_buf);
        if (t == -1) {
            return inter::NativeToFakeluaNil(state);
        }
        return inter::NativeToFakeluaInt(state, static_cast<int64_t>(t));
    });

    // os.tmpname() — POSIX 用 mkstemp 创建 0600 独占文件，Windows 用 CREATE_NEW
    RegisterNativeFunction(s, "os.tmpname", 0, false, [](State *state, CVar *args, int n) -> CVar {
        (void) args;
        (void) n;
        std::error_code ec;
        auto dir = fs::temp_directory_path(ec);
        if (ec) return inter::NativeToFakeluaNil(state);
#if !defined(_WIN32)
        std::string tmpl = (dir / "lua_XXXXXX").string();
        std::vector<char> buf(tmpl.begin(), tmpl.end());
        buf.push_back('\0');
#if defined(__linux__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__)
        int fd = ::mkostemp(buf.data(), O_CLOEXEC);
#else
        int fd = ::mkstemp(buf.data());
#endif
        if (fd < 0) return inter::NativeToFakeluaNil(state);
        ::fchmod(fd, 0600);
        ::close(fd);
        return inter::NativeToFakeluaStringView(state, std::string_view(buf.data()));
#else
        for (int i = 0; i < 32; ++i) {
            auto p = dir / UniquePathModel("lua_%%%%-%%%%-%%%%-%%%%");
            if (ec) return inter::NativeToFakeluaNil(state);
            HANDLE h = ::CreateFileW(p.wstring().c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h == INVALID_HANDLE_VALUE) continue;
            ::CloseHandle(h);
            return inter::NativeToFakeluaStringView(state, p.string());
        }
        return inter::NativeToFakeluaNil(state);
#endif
    });

    // --- 文件系统扩展（Lua 5.4 os 没有这些）---

    RegisterNativeFunction(s, "os.exists", 1, false, [](State *state, CVar *args, int n) -> CVar {
        auto p = PathArg(state, args, n, 0, "os.exists");
        std::error_code ec;
        return inter::NativeToFakeluaBool(state, fs::exists(p, ec) && !ec);
    });

    RegisterNativeFunction(s, "os.isfile", 1, false, [](State *state, CVar *args, int n) -> CVar {
        auto p = PathArg(state, args, n, 0, "os.isfile");
        std::error_code ec;
        return inter::NativeToFakeluaBool(state, fs::is_regular_file(p, ec) && !ec);
    });

    RegisterNativeFunction(s, "os.isdir", 1, false, [](State *state, CVar *args, int n) -> CVar {
        auto p = PathArg(state, args, n, 0, "os.isdir");
        std::error_code ec;
        return inter::NativeToFakeluaBool(state, fs::is_directory(p, ec) && !ec);
    });

    RegisterNativeFunction(s, "os.filesize", 1, false, [](State *state, CVar *args, int n) -> CVar {
        auto p = PathArg(state, args, n, 0, "os.filesize");
        std::error_code ec;
        auto sz = fs::file_size(p, ec);
        if (ec) return inter::NativeToFakeluaNil(state);
        return inter::NativeToFakeluaLonglong(state, static_cast<long long>(sz));
    });

    RegisterNativeFunction(s, "os.mtime", 1, false, [](State *state, CVar *args, int n) -> CVar {
        auto p = PathArg(state, args, n, 0, "os.mtime");
        std::error_code ec;
        auto ft = fs::last_write_time(p, ec);
        if (ec) return inter::NativeToFakeluaNil(state);
        // std::filesystem::file_time_type 的纪元未定义，换到系统纪元再取秒。
        // 不用 clock_cast：部分 libc++ 版本没有该 API。用两个时钟各自的
        // now() 差出纪元偏移（两次 now 间隔微秒级，对秒精度足够）。
        const auto delta = std::chrono::system_clock::now().time_since_epoch() -
                           fs::file_time_type::clock::now().time_since_epoch();
        const auto since_epoch = ft.time_since_epoch() + delta;
        auto secs = std::chrono::duration_cast<std::chrono::seconds>(since_epoch).count();
        return inter::NativeToFakeluaLonglong(state, static_cast<long long>(secs));
    });

    RegisterNativeFunction(s, "os.mkdir", 1, false, [](State *state, CVar *args, int n) -> CVar {
        auto p = PathArg(state, args, n, 0, "os.mkdir");
        std::error_code ec;
        fs::create_directories(p, ec);
        if (ec) return inter::NativeToFakeluaNil(state);
        return BoolOrNil(state, fs::is_directory(p, ec) && !ec);
    });

    RegisterNativeFunction(s, "os.remove_all", 1, false, [](State *state, CVar *args, int n) -> CVar {
        auto p = PathArg(state, args, n, 0, "os.remove_all");
        std::error_code ec;
        auto nrm = fs::remove_all(p, ec);
        if (ec) return inter::NativeToFakeluaNil(state);
        return inter::NativeToFakeluaLonglong(state, static_cast<long long>(nrm));
    });

    RegisterNativeFunction(s, "os.copy", 2, false, [](State *state, CVar *args, int n) -> CVar {
        auto from = PathArg(state, args, n, 0, "os.copy");
        auto to = PathArg(state, args, n, 1, "os.copy");
        std::error_code ec;
        fs::copy(from, to, fs::copy_options::overwrite_existing | fs::copy_options::recursive, ec);
        return BoolOrNil(state, !ec);
    });

    RegisterNativeFunction(s, "os.listdir", 1, false, [](State *state, CVar *args, int n) -> CVar {
        auto p = PathArg(state, args, n, 0, "os.listdir");
        std::error_code ec;
        if (!fs::is_directory(p, ec) || ec) return inter::NativeToFakeluaNil(state);
        std::vector<std::string> names;
        fs::directory_iterator it(p, ec), end;
        for (; !ec && it != end; it.increment(ec)) {
            names.push_back(it->path().filename().string());
        }
        if (ec && names.empty()) return inter::NativeToFakeluaNil(state);
        std::sort(names.begin(), names.end());
        CVar tbl = TableHelper::CreateTable(state);
        for (size_t i = 0; i < names.size(); ++i) {
            TableHelper::SetTableInt(state, tbl, static_cast<int64_t>(i + 1), inter::NativeToFakeluaString(state, names[i]));
        }
        return tbl;
    });

    RegisterNativeFunction(s, "os.getcwd", 0, false, [](State *state, CVar * /*args*/, int /*n*/) -> CVar {
        std::error_code ec;
        auto p = fs::current_path(ec);
        if (ec) return inter::NativeToFakeluaNil(state);
        return inter::NativeToFakeluaStringView(state, p.string());
    });

    RegisterNativeFunction(s, "os.chdir", 1, false, [](State *state, CVar *args, int n) -> CVar {
        auto p = PathArg(state, args, n, 0, "os.chdir");
        std::error_code ec;
        fs::current_path(p, ec);
        return BoolOrNil(state, !ec);
    });

    RegisterNativeFunction(s, "os.absolute", 1, false, [](State *state, CVar *args, int n) -> CVar {
        auto p = PathArg(state, args, n, 0, "os.absolute");
        std::error_code ec;
        auto abs = fs::absolute(p, ec);
        if (ec) return inter::NativeToFakeluaNil(state);
        return inter::NativeToFakeluaStringView(state, abs.lexically_normal().string());
    });

    RegisterNativeFunction(s, "os.canonical", 1, false, [](State *state, CVar *args, int n) -> CVar {
        auto p = PathArg(state, args, n, 0, "os.canonical");
        std::error_code ec;
        auto c = fs::weakly_canonical(p, ec);
        if (ec) return inter::NativeToFakeluaNil(state);
        return inter::NativeToFakeluaStringView(state, c.string());
    });

    RegisterNativeFunction(s, "os.join", 0, true, [](State *state, CVar *args, int n) -> CVar {
        if (n < 1) return inter::NativeToFakeluaStringView(state, "");
        fs::path p;
        for (int i = 0; i < n; ++i) {
            CVar a = inter::GetNativeArg(state, args, n, i);
            CheckStringArg(a, i + 1, "os.join");
            std::string tmp;
            p /= std::string(GetStringArgView(a, tmp));
        }
        return inter::NativeToFakeluaStringView(state, p.lexically_normal().string());
    });

    RegisterNativeFunction(s, "os.dirname", 1, false, [](State *state, CVar *args, int n) -> CVar {
        auto p = PathArg(state, args, n, 0, "os.dirname");
        return inter::NativeToFakeluaStringView(state, p.parent_path().string());
    });

    RegisterNativeFunction(s, "os.basename", 1, false, [](State *state, CVar *args, int n) -> CVar {
        auto p = PathArg(state, args, n, 0, "os.basename");
        return inter::NativeToFakeluaStringView(state, p.filename().string());
    });

    RegisterNativeFunction(s, "os.extension", 1, false, [](State *state, CVar *args, int n) -> CVar {
        auto p = PathArg(state, args, n, 0, "os.extension");
        return inter::NativeToFakeluaStringView(state, p.extension().string());
    });

    // os.argc() -> 程序启动参数个数（不含 argv[0]/脚本路径）
    RegisterNativeFunction(s, "os.argc", 0, false, [](State *state, CVar *, int) -> CVar {
        return inter::NativeToFakeluaInt(state, static_cast<int64_t>(state->GetProgramArgs().size()));
    });

    // os.argv(i) -> 1-based 参数字符串；越界或非正下标返回 nil
    RegisterNativeFunction(s, "os.argv", 1, false, [](State *state, CVar *args, int n) -> CVar {
        const int64_t i = GetIntArg(state, args, n, 0, 0);
        const auto &pargs = state->GetProgramArgs();
        if (i < 1 || static_cast<size_t>(i) > pargs.size()) {
            return inter::NativeToFakeluaNil(state);
        }
        return inter::NativeToFakeluaString(state, pargs[static_cast<size_t>(i - 1)]);
    });

    // os.args() -> 1-based 参数表（与 AOT 胶水里的 flua.args() 同口径）
    RegisterNativeFunction(s, "os.args", 0, false, [](State *state, CVar *, int) -> CVar {
        CVar tbl = TableHelper::CreateTable(state);
        const auto &pargs = state->GetProgramArgs();
        for (size_t i = 0; i < pargs.size(); ++i) {
            TableHelper::SetTableInt(state, tbl, static_cast<int64_t>(i + 1), inter::NativeToFakeluaString(state, pargs[i]));
        }
        return tbl;
    });

    // os.sleep(ms)
    RegisterNativeFunction(s, "os.sleep", 1, false, [](State *state, CVar *args, int n) -> CVar {
        int64_t ms = GetIntArg(state, args, n, 0, 0);
        if (ms > 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(ms));
        }
        return inter::NativeToFakeluaNil(state);
    });
}

}// namespace fakelua::os
