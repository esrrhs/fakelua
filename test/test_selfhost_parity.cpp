// Stage 2+ 全语料差分测试：同一全新 State 环境下，逐文件比对种子 C++ 前端
// （CompileFile）与纯 Lua 编译器（selfhost/compiler.lua）的接受/拒绝结论，
// 双双拒绝时比对错误类别（关键短语 + 涉及名字）。目标：前端完全对标——
// Lua 编译器能编的与种子能编的完全一致，拒绝的原因也一致。
// 注意两边环境刻意相同：种子用默认 FakeluaStateGuard 注册表，Lua 编译器用
// 与之核对过的内置符号表；单元测试额外注册的宿主符号两边都不给，一致拒绝即对标。
#include "fakelua.h"
#include "gtest/gtest.h"

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {

using namespace fakelua;

std::string ReadAll(const std::filesystem::path &p) {
    std::ifstream ifs(p, std::ios::binary);
    std::ostringstream ss;
    ss << ifs.rdbuf();
    return ss.str();
}

std::string QuotedAfter(const std::string &msg, const std::string &marker) {
    // marker 不含尾随引号；从 marker 之后找第一对引号内的名字
    const auto pos = msg.find(marker);
    if (pos == std::string::npos) return "";
    const auto begin = msg.find('\'', pos + marker.size());
    if (begin == std::string::npos) return "";
    const auto end = msg.find('\'', begin + 1);
    if (end == std::string::npos) return "";
    return msg.substr(begin + 1, end - begin - 1);
}

bool Contains(const std::string &msg, const std::string &needle) {
    return msg.find(needle) != std::string::npos;
}

// 把两侧错误原文归一为类别键：类别短语 + 关键名字（变量/标签/函数名）。
std::string Category(const std::string &msg) {
    if (Contains(msg, "unsupported file-level statement")) {
        const auto pos = msg.find("unsupported file-level statement");
        std::string tail = msg.substr(pos + std::string("unsupported file-level statement").size());
        std::string word;
        for (char c: tail) {
            if (word.empty() && (c == ' ' || c == '\t')) continue;
            if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) {
                word += c;
            } else {
                break;
            }
        }
        return "file-level:" + word;
    }
    if (Contains(msg, "Unsupported function name with method definition")) return "unsupported-method-def";
    if (Contains(msg, "Unsupported function name with")) {
        const auto pos = msg.find("Unsupported function name with");
        std::string tail = msg.substr(pos + std::string("Unsupported function name with").size());
        std::string digits;
        for (char c: tail) {
            if (digits.empty() && (c == ' ' || c == '\t')) continue;
            if (c >= '0' && c <= '9') {
                digits += c;
            } else {
                break;
            }
        }
        return "unsupported-func-name:" + digits;
    }
    if (Contains(msg, "goto target '") || Contains(msg, "no visible label '")) {
        const std::string name = Contains(msg, "goto target '") ? QuotedAfter(msg, "goto target ") : QuotedAfter(msg, "no visible label ");
        return "goto-not-found:" + name;
    }
    if (Contains(msg, "jumps over local variable declaration")) {
        return "goto-skip-local:" + QuotedAfter(msg, "goto ");
    }
    if (Contains(msg, "already defined")) {
        return "label-dup:" + QuotedAfter(msg, "label ");
    }
    if (Contains(msg, "unknown variable '") || Contains(msg, "undeclared variable '")) {
        const std::string name = Contains(msg, "unknown variable '") ? QuotedAfter(msg, "unknown variable ") : QuotedAfter(msg, "undeclared variable ");
        return "unknown-var:" + name;
    }
    if (Contains(msg, "cannot reassign file-level constant '")) {
        return "file-const:" + QuotedAfter(msg, "cannot reassign file-level constant ");
    }
    if (Contains(msg, "cannot reassign file-level function '")) {
        return "file-func:" + QuotedAfter(msg, "cannot reassign file-level function ");
    }
    if (Contains(msg, "attempt to assign to const variable '")) {
        return "const-assign:" + QuotedAfter(msg, "attempt to assign to const variable ");
    }
    if (Contains(msg, "wrong number of arguments to '")) {
        return "arity:" + QuotedAfter(msg, "wrong number of arguments to ");
    }
    if (Contains(msg, "cannot be used as a value")) {
        return "native-as-value:" + QuotedAfter(msg, "native function ");
    }
    if (Contains(msg, "unknown attribute '")) {
        return "unknown-attr:" + QuotedAfter(msg, "unknown attribute ");
    }
    if (Contains(msg, "break") && Contains(msg, "loop")) return "break-outside-loop";
    if (Contains(msg, "continue") && Contains(msg, "loop")) return "continue-outside-loop";
    if (Contains(msg, "named function statement is not allowed here")) return "named-func-not-allowed";
    if (Contains(msg, "vararg")) return "vararg-misuse";
    if (Contains(msg, "duplicate global const variable:")) {
        const auto pos = msg.find("duplicate global const variable:");
        std::string tail = msg.substr(pos + std::string("duplicate global const variable:").size());
        std::string word;
        for (char c: tail) {
            if (word.empty() && (c == ' ' || c == '\t')) continue;
            if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_') {
                word += c;
            } else {
                break;
            }
        }
        return "duplicate-global-const:" + word;
    }
    if (Contains(msg, "the param name is duplicated:")) {
        const auto pos = msg.find("the param name is duplicated:");
        std::string tail = msg.substr(pos + std::string("the param name is duplicated:").size());
        std::string word;
        for (char c: tail) {
            if (word.empty() && (c == ' ' || c == '\t')) continue;
            if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_') {
                word += c;
            } else {
                break;
            }
        }
        return "param-duplicate:" + word;
    }
    if (Contains(msg, "local variable count")) return "local-count-mismatch";
    if (Contains(msg, "assign stmt var count")) return "assign-count-mismatch";
    if (Contains(msg, "function uses too many registers")) return "too-many-registers";
    if (Contains(msg, "must be initialized")) return "const-must-init";
    if (Contains(msg, "FakeluaCallByName: function '")) {
        return "callbyname-notfound:" + QuotedAfter(msg, "FakeluaCallByName: function ");
    }
    if (Contains(msg, "must be the last statement in a block")) return "return-not-last";
    if (Contains(msg, "FAKELUA_SET_TABLE expects exactly")) return "set-table-arity";
    if (Contains(msg, "named function statement is not allowed here")) return "named-func-not-allowed";
    if (Contains(msg, "duplicate key in table constructor: ")) {
        const auto pos = msg.find("duplicate key in table constructor: ");
        std::string tail = msg.substr(pos + std::string("duplicate key in table constructor: ").size());
        std::string word;
        for (char c: tail) {
            if (word.empty() && (c == ' ' || c == '\t')) continue;
            if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.') {
                word += c;
            } else {
                break;
            }
        }
        return "dup-key:" + word;
    }
    if (Contains(msg, "'for' step is zero")) return "for-zero-step";
    if (Contains(msg, "function input parameters exceed limit")) return "param-limit";
    if (Contains(msg, "local variable conflicts with global constant: ")) {
        const auto pos = msg.find("local variable conflicts with global constant: ");
        std::string tail = msg.substr(pos + std::string("local variable conflicts with global constant: ").size());
        std::string word;
        for (char c: tail) {
            if (word.empty() && (c == ' ' || c == '\t')) continue;
            if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_') {
                word += c;
            } else {
                break;
            }
        }
        return "shadow-global-const:" + word;
    }
    if (Contains(msg, "jumps over local variable declaration")) {
        return "continue-skip-local";
    }
    if (Contains(msg, "... is not supported")) return "vararg-chunk";
    if (Contains(msg, "number has no integer representation")) return "const-no-int-repr";
    if (Contains(msg, "attempt to perform arithmetic on non-numeric value")) return "const-arith-non-numeric";
    if (Contains(msg, "attempt to perform bitwise operation on non-numeric value")) return "const-bitwise-non-numeric";
    if (Contains(msg, "attempt to get length of a non-string/table value")) return "const-len-non-string";
    if (Contains(msg, "attempt to concatenate a non-string value")) return "const-concat-non-string";
    if (Contains(msg, "floor division by zero")) return "const-floordiv-zero";
    if (Contains(msg, "modulo by zero")) return "const-mod-zero";
    static const char *kLexerPhrases[] = {
        "unfinished long string", "unfinished long comment", "unfinished string",
        "malformed number", "invalid character", "ReplaceEscapeChars",
    };
    for (const char *phrase: kLexerPhrases) {
        if (Contains(msg, phrase)) return std::string("lexer:") + phrase;
    }
    if (Contains(msg, "syntax error")) return "syntax";
    if (Contains(msg, "expected")) return "syntax-expected";
    return "other:" + msg.substr(0, 120);
}

// 按本构建实际开启的模块拼 roots CSV（与种子 State 注册表同源），供 Lua 编译器裁剪模块根。
std::string EnabledRootsCsv() {
    std::string csv = "string,table,math,os,io,utf8,flua";
    auto add = [&csv](bool on, const char *name) {
        if (on) {
            csv += ",";
            csv += name;
        }
    };
    auto flag = [](int v) { return v != 0; };
    (void) flag;
#if defined(FAKELUA_WITH_NET) && FAKELUA_WITH_NET
    add(true, "net");
#endif
#if defined(FAKELUA_WITH_HTTP) && FAKELUA_WITH_HTTP
    add(true, "http");
#endif
#if defined(FAKELUA_WITH_URL) && FAKELUA_WITH_URL
    add(true, "url");
#endif
#if defined(FAKELUA_WITH_TIMER) && FAKELUA_WITH_TIMER
    add(true, "timer");
#endif
#if defined(FAKELUA_WITH_RUNTIME) && FAKELUA_WITH_RUNTIME
    add(true, "runtime");
#endif
#if defined(FAKELUA_WITH_EVENT) && FAKELUA_WITH_EVENT
    add(true, "event");
#endif
#if defined(FAKELUA_WITH_MYSQL) && FAKELUA_WITH_MYSQL
    add(true, "mysql");
    add(true, "mysql_pool");
#endif
#if defined(FAKELUA_WITH_REDIS) && FAKELUA_WITH_REDIS
    add(true, "redis");
#endif
#if defined(FAKELUA_WITH_CRYPTO) && FAKELUA_WITH_CRYPTO
    add(true, "crypto");
#endif
#if defined(FAKELUA_WITH_COMPRESS) && FAKELUA_WITH_COMPRESS
    add(true, "compress");
#endif
#if defined(FAKELUA_WITH_JSON) && FAKELUA_WITH_JSON
    add(true, "json");
#endif
#if defined(FAKELUA_WITH_SERIALIZE) && FAKELUA_WITH_SERIALIZE
    add(true, "serialize");
#endif
#if defined(FAKELUA_WITH_PROTOBUF) && FAKELUA_WITH_PROTOBUF
    add(true, "protobuf");
#endif
#if defined(FAKELUA_WITH_CONTAINER) && FAKELUA_WITH_CONTAINER
    add(true, "container");
#endif
#if defined(FAKELUA_WITH_YAML) && FAKELUA_WITH_YAML
    add(true, "yaml");
#endif
#if defined(FAKELUA_WITH_XML) && FAKELUA_WITH_XML
    add(true, "xml");
#endif
#if defined(FAKELUA_WITH_TOML) && FAKELUA_WITH_TOML
    add(true, "toml");
#endif
#if defined(FAKELUA_WITH_INI) && FAKELUA_WITH_INI
    add(true, "ini");
#endif
#if defined(FAKELUA_WITH_CSV) && FAKELUA_WITH_CSV
    add(true, "csv");
#endif
#if defined(FAKELUA_WITH_SQLITE) && FAKELUA_WITH_SQLITE
    add(true, "sqlite");
#endif
#if defined(FAKELUA_WITH_PROCESS) && FAKELUA_WITH_PROCESS
    add(true, "process");
#endif
#if defined(FAKELUA_WITH_LOG) && FAKELUA_WITH_LOG
    add(true, "log");
#endif
#if defined(FAKELUA_WITH_RANDOM) && FAKELUA_WITH_RANDOM
    add(true, "random");
#endif
    return csv;
}

std::string LuaVersionString(const std::filesystem::path &root) {
    const std::string header = ReadAll(root / "include" / "fakelua.h");
    const std::string marker = "FAKELUA_VERSION_STRING";
    const auto pos = header.find(marker);
    if (pos == std::string::npos) return "";
    const auto q1 = header.find('"', pos + marker.size());
    if (q1 == std::string::npos) return "";
    const auto q2 = header.find('"', q1 + 1);
    if (q2 == std::string::npos) return "";
    return header.substr(q1 + 1, q2 - q1 - 1);
}

} // namespace

TEST(selfhost_parity, corpus_matches_seed_frontend) {
    const std::filesystem::path root = SELFHOST_ROOT;
    const std::filesystem::path header_path = root / "src" / "compile" / "c_runtime_cov.h";
    const std::string version = LuaVersionString(root);
    ASSERT_FALSE(version.empty());
    ASSERT_TRUE(std::filesystem::exists(header_path));

    // Lua 编译器侧：编译一次 compiler.lua + parity harness 后反复调用 compile_check
    FakeluaStateGuard lua_guard;
    State *lua_state = lua_guard.GetState();
    {
        CompileConfig cfg;
        cfg.disable_jit[JIT_GCC] = true;
        cfg.disable_jit[JIT_INTERP] = true;
        CompileFile(lua_state, (root / "selfhost" / "compiler.lua").string(), cfg);
        CompileFile(lua_state, (root / "selfhost" / "parity_harness.lua").string(), cfg);
    }

    std::vector<std::filesystem::path> files;
    for (const auto &entry: std::filesystem::recursive_directory_iterator(root / "test" / "lua")) {
        if (entry.is_regular_file() && entry.path().extension() == ".lua") {
            files.push_back(entry.path());
        }
    }
    std::sort(files.begin(), files.end());
    ASSERT_GT(files.size(), 1000);

    struct Mismatch {
        std::string file;
        std::string seed;
        std::string lua;
    };
    std::vector<Mismatch> mismatches;
    int checked = 0;

    for (const auto &path: files) {
        // 种子侧：全新 State（只有默认注册表），TCC 后端编译
        bool seed_ok = false;
        std::string seed_msg;
        {
            FakeluaStateGuard seed_guard;
            State *seed_state = seed_guard.GetState();
            SetDebugLogLevel(seed_state, 0);
            CompileConfig cfg;
            // aot_mode：完整前端+代码生成但不执行 __fakelua_init，与 Lua 侧
            // compile-only（只生成 C 文本）同口径；常量求值类运行时错误不算编译差异。
            cfg.aot_mode = true;
            cfg.disable_jit[JIT_GCC] = true;
            cfg.disable_jit[JIT_INTERP] = true;
            try {
                CompileFile(seed_state, path.string(), cfg);
                seed_ok = true;
            } catch (const std::exception &e) {
                seed_msg = e.what();
            }
        }
        // Lua 侧：同一文件走纯 Lua 编译器
        std::string lua_out;
        Call(lua_state, JIT_TCC, "parity.run", lua_out, path.string(), header_path.string(), version, EnabledRootsCsv());
        const bool lua_ok = lua_out == "OK";
        ++checked;

        if (seed_ok != lua_ok) {
            mismatches.push_back({path.string(), seed_ok ? "OK" : seed_msg, lua_out});
            continue;
        }
        if (!seed_ok && Category(seed_msg) != Category(lua_out)) {
            mismatches.push_back({path.string(), seed_msg, lua_out});
        }
    }

    EXPECT_GT(checked, 1000);
    if (!mismatches.empty()) {
        std::ostringstream out;
        out << mismatches.size() << " corpus parity mismatches:\n";
        const size_t show = mismatches.size();
        for (size_t i = 0; i < show; ++i) {
            out << "  " << mismatches[i].file << "\n"
                << "    seed: " << mismatches[i].seed.substr(0, 300) << "\n"
                << "    lua:  " << mismatches[i].lua.substr(0, 300) << "\n";
        }
        FAIL() << out.str();
    }
}
