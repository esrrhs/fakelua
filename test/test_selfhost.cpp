// Selfhost 差分与不动点测试（原 test_selfhost_lexer / test_selfhost_compiler / test_selfhost_parity）：
// Stage 1：纯 Lua 词法分析器（selfhost/lexer.lua）对 test/lua 全语料的 token 流必须与
//          C++ flex 版本（MyFlexer）逐 token 一致（种类、文本值、起止行列）；词法错误
//          的文件比对错误关键短语。
// Stage 2：自举不动点（仅静态构建）——种子运行 selfhost/compiler.lua 编译自身 → C1+glue，
//          链出 compiler_v1 再编译同一源码 → C2，要求 C1 与 C2 逐字节一致，且样例行为正确。
// Stage 2+：全语料差分——同一全新 State 下逐文件比对种子 CompileFile 与纯 Lua 编译器的
//          接受/拒绝结论；双双拒绝时比对错误类别。两边环境刻意相同（默认注册表 /
//          核对过的内置符号表），单元测试额外注册的宿主符号两边都不给。
#include "compile/bison/parser.h"
#include "compile/my_flexer.h"
#include "fakelua.h"
#include "state/state.h"
#include "gtest/gtest.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#if !defined(_WIN32) && !FAKELUA_BUILD_SHARED
#include <sys/wait.h>
#endif

namespace {

using namespace fakelua;

std::string ReadFile(const std::filesystem::path &p) {
    std::ifstream ifs(p, std::ios::binary);
    std::ostringstream ss;
    ss << ifs.rdbuf();
    return ss.str();
}

std::string KindName(yy::parser::symbol_kind_type kind) {
    using K = yy::parser::symbol_kind;
    switch (kind) {
        case K::S_NUMBER: return "NUMBER";
        case K::S_STRING: return "STRING";
        case K::S_IDENTIFIER: return "IDENTIFIER";
        case K::S_AND: return "AND";
        case K::S_BREAK: return "BREAK";
        case K::S_CONTINUE: return "CONTINUE";
        case K::S_DO: return "DO";
        case K::S_ELSE: return "ELSE";
        case K::S_ELSEIF: return "ELSEIF";
        case K::S_END: return "END";
        case K::S_FALSES: return "FALSES";
        case K::S_FOR: return "FOR";
        case K::S_FUNCTION: return "FUNCTION";
        case K::S_GOTO: return "GOTO";
        case K::S_IF: return "IF";
        case K::S_IN: return "IN";
        case K::S_LOCAL: return "LOCAL";
        case K::S_NIL: return "NIL";
        case K::S_NOT: return "NOT";
        case K::S_OR: return "OR";
        case K::S_REPEAT: return "REPEAT";
        case K::S_RETURN: return "RETURN";
        case K::S_THEN: return "THEN";
        case K::S_TRUE: return "TRUE";
        case K::S_UNTIL: return "UNTIL";
        case K::S_WHILE: return "WHILE";
        case K::S_MOD: return "MOD";
        case K::S_BITAND: return "BITAND";
        case K::S_BITOR: return "BITOR";
        case K::S_BITNOT: return "BITNOT";
        case K::S_MORE: return "MORE";
        case K::S_LESS: return "LESS";
        case K::S_NUMBER_SIGN: return "NUMBER_SIGN";
        case K::S_POW: return "POW";
        case K::S_SEMICOLON: return "SEMICOLON";
        case K::S_COLON: return "COLON";
        case K::S_COMMA: return "COMMA";
        case K::S_DOT: return "DOT";
        case K::S_CONCAT: return "CONCAT";
        case K::S_VAR_PARAMS: return "VAR_PARAMS";
        case K::S_EQUAL: return "EQUAL";
        case K::S_MORE_EQUAL: return "MORE_EQUAL";
        case K::S_LESS_EQUAL: return "LESS_EQUAL";
        case K::S_NOT_EQUAL: return "NOT_EQUAL";
        case K::S_LEFT_SHIFT: return "LEFT_SHIFT";
        case K::S_RIGHT_SHIFT: return "RIGHT_SHIFT";
        case K::S_GOTO_TAG: return "GOTO_TAG";
        case K::S_ASSIGN: return "ASSIGN";
        case K::S_MINUS: return "MINUS";
        case K::S_PLUS: return "PLUS";
        case K::S_STAR: return "STAR";
        case K::S_SLASH: return "SLASH";
        case K::S_LPAREN: return "LPAREN";
        case K::S_RPAREN: return "RPAREN";
        case K::S_LCURLY: return "LCURLY";
        case K::S_RCURLY: return "RCURLY";
        case K::S_LSQUARE: return "LSQUARE";
        case K::S_RSQUARE: return "RSQUARE";
        case K::S_DOUBLE_SLASH: return "DOUBLE_SLASH";
        default: return "UNKNOWN_KIND_" + std::to_string(static_cast<int>(kind));
    }
}

// C++ 侧规范化：与 Lua harness.run 的输出同格式。词法错误返回 "ERROR:<msg>"。
std::string CppCanonical(State *s, const std::filesystem::path &path) {
    MyFlexer lexer;
    lexer.SetState(s);
    lexer.InputFile(path.string());
    std::ostringstream out;
    bool first = true;
    try {
        for (;;) {
            auto sym = lexer.MyYylex();
            const auto kind = sym.kind();
            if (kind == yy::parser::symbol_kind::S_YYEOF) break;
            std::string value;
            if (kind == yy::parser::symbol_kind::S_NUMBER || kind == yy::parser::symbol_kind::S_STRING ||
                kind == yy::parser::symbol_kind::S_IDENTIFIER) {
                value = sym.value.as<std::string>();
            }
            if (!first) out << "\n";
            first = false;
            out << KindName(kind) << "|" << value << "|" << sym.location.begin.line << "," << sym.location.begin.column << ","
                << sym.location.end.line << "," << sym.location.end.column;
        }
    } catch (const yy::parser::syntax_error &e) {
        return std::string("ERROR:") + e.what();
    }
    return out.str();
}

std::string ErrorPhrase(const std::string &text) {
    static const char *kPhrases[] = {
            "unfinished long string", "unfinished long comment", "unfinished string",
            "malformed number", "invalid character",
    };
    for (const char *p: kPhrases) {
        if (text.find(p) != std::string::npos) return p;
    }
    return "";
}

std::string FirstDiffContext(const std::string &a, const std::string &b) {
    size_t i = 0;
    while (i < a.size() && i < b.size() && a[i] == b[i]) ++i;
    std::ostringstream out;
    out << "first diff at byte " << i << " (cpp len " << a.size() << ", lua len " << b.size() << ")\n";
    const size_t lo = i > 80 ? i - 80 : 0;
    out << "cpp: ..." << a.substr(lo, 200) << "\n";
    out << "lua: ..." << b.substr(lo, 200);
    return out.str();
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
    const std::string header = ReadFile(root / "include" / "fakelua.h");
    const std::string marker = "FAKELUA_VERSION_STRING";
    const auto pos = header.find(marker);
    if (pos == std::string::npos) return "";
    const auto q1 = header.find('"', pos + marker.size());
    if (q1 == std::string::npos) return "";
    const auto q2 = header.find('"', q1 + 1);
    if (q2 == std::string::npos) return "";
    return header.substr(q1 + 1, q2 - q1 - 1);
}

#if !defined(_WIN32) && !FAKELUA_BUILD_SHARED

std::filesystem::path ExeDir() {
    char buf[4096];
    const ssize_t n = ::readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n <= 0) return ".";
    buf[n] = '\0';
    return std::filesystem::path(buf).parent_path();
}

bool WriteFile(const std::filesystem::path &p, const std::string &text) {
    std::ofstream ofs(p, std::ios::binary);
    ofs << text;
    return static_cast<bool>(ofs);
}

std::string Q(const std::string &s) {
    std::string out = "'";
    for (char c: s) {
        if (c == '\'') out += "'\\''";
        else out += c;
    }
    out += "'";
    return out;
}

int RunShell(const std::string &cmd) {
    const int rc = std::system(cmd.c_str());
    if (rc == -1) return -1;
    if (WIFEXITED(rc)) return WEXITSTATUS(rc);
    return -1;
}

struct Deps {
    std::vector<std::string> include_dirs;
    std::vector<std::string> defines;
    std::vector<std::string> libraries;
    std::vector<std::string> libflags;
};

Deps LoadDeps(const std::filesystem::path &path) {
    Deps d;
    std::ifstream ifs(path);
    std::string line;
    while (std::getline(ifs, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line.front() == '#') continue;
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = line.substr(0, eq);
        const std::string value = line.substr(eq + 1);
        if (value.empty()) continue;
        if (key == "INCLUDE_DIR") d.include_dirs.push_back(value);
        else if (key == "DEFINE") d.defines.push_back(value);
        else if (key == "LIBRARY") d.libraries.push_back(value);
        else if (key == "LIBFLAG") d.libflags.push_back(value);
    }
    return d;
}

bool BuildExe(const std::filesystem::path &cfile, const std::filesystem::path &gluecpp,
              const std::filesystem::path &outexe, const Deps &deps, const std::filesystem::path &work) {
    const char *env_cc = std::getenv("FAKELUA_CC");
    const char *env_cxx = std::getenv("FAKELUA_CXX");
    const std::string cc = env_cc && *env_cc ? env_cc : "gcc";
    const std::string cxx = env_cxx && *env_cxx ? env_cxx : "g++";
    const auto prog_o = work / "prog.o";
    const auto glue_o = work / "glue.o";
    if (RunShell(cc + " -O1 -DFAKELUA_JIT_TYPE=1 -c " + Q(cfile.string()) + " -o " + Q(prog_o.string())) != 0) return false;
    {
        std::string cmd = cxx + " -O1 -std=c++23";
        for (const auto &d: deps.defines) cmd += " -D" + d;
        for (const auto &d: deps.include_dirs) cmd += " -I" + Q(d);
        cmd += " -c " + Q(gluecpp.string()) + " -o " + Q(glue_o.string());
        if (RunShell(cmd) != 0) return false;
    }
    {
        std::string cmd = cxx + " -O1 -pthread " + Q(glue_o.string()) + " " + Q(prog_o.string()) + " -Wl,--start-group";
        for (const auto &lib: deps.libraries) cmd += " " + Q(lib);
        cmd += " -Wl,--end-group";
        for (const auto &f: deps.libflags) cmd += " " + f;
        cmd += " -o " + Q(outexe.string());
        if (RunShell(cmd) != 0) return false;
    }
    return true;
}

#endif

} // namespace

TEST(selfhost_lexer, tokenize_matches_flexer_on_corpus) {
    const std::filesystem::path root = SELFHOST_ROOT;
    const std::filesystem::path lexer_lua = root / "selfhost" / "lexer.lua";
    const std::filesystem::path harness_lua = root / "selfhost" / "lexer_harness.lua";
    ASSERT_TRUE(std::filesystem::exists(lexer_lua)) << lexer_lua;
    ASSERT_TRUE(std::filesystem::exists(harness_lua)) << harness_lua;

    FakeluaStateGuard guard;
    State *s = guard.GetState();
    CompileConfig cfg;
    cfg.disable_jit[JIT_GCC] = true;
    cfg.disable_jit[JIT_INTERP] = true;
    CompileFile(s, lexer_lua.string(), cfg);
    CompileFile(s, harness_lua.string(), cfg);

    std::vector<std::filesystem::path> files;
    for (const auto &entry: std::filesystem::recursive_directory_iterator(root / "test" / "lua")) {
        if (entry.is_regular_file() && entry.path().extension() == ".lua") {
            files.push_back(entry.path());
        }
    }
    files.push_back(root / "cmd" / "test.lua");
    files.push_back(lexer_lua);
    files.push_back(harness_lua);
    files.push_back(root / "selfhost" / "compiler.lua");
    std::sort(files.begin(), files.end());
    ASSERT_FALSE(files.empty());

    int checked = 0;
    int error_files = 0;
    for (const auto &path: files) {
        const std::string cpp = CppCanonical(s, path);
        std::string lua;
        Call(s, JIT_TCC, "harness.run", lua, path.string());
        ++checked;
        if (cpp.rfind("ERROR:", 0) == 0 || lua.rfind("ERROR:", 0) == 0) {
            ++error_files;
            EXPECT_EQ(ErrorPhrase(cpp), ErrorPhrase(lua)) << path << "\ncpp: " << cpp << "\nlua: " << lua;
            continue;
        }
        ASSERT_EQ(cpp, lua) << path << "\n" << FirstDiffContext(cpp, lua);
    }
    EXPECT_GT(checked, 500);
    // 语料里应有极少数故意写错的语法文件（若有）；0 也合法，这里只记录覆盖数。
    (void) error_files;
}

#if !defined(_WIN32) && !FAKELUA_BUILD_SHARED

TEST(selfhost_compiler, byte_identical_fixed_point) {
    const std::filesystem::path root = SELFHOST_ROOT;
    const std::filesystem::path compiler_lua = root / "selfhost" / "compiler.lua";
    const std::filesystem::path runtime_hdr = root / "src" / "compile" / "c_runtime_cov.h";
    ASSERT_TRUE(std::filesystem::exists(compiler_lua)) << compiler_lua;
    ASSERT_TRUE(std::filesystem::exists(runtime_hdr)) << runtime_hdr;

    const Deps deps = LoadDeps(ExeDir() / "fakelua_aot_deps.txt");
    ASSERT_FALSE(deps.libraries.empty()) << "fakelua_aot_deps.txt missing next to unit_tests (static build required)";

    const auto work = std::filesystem::temp_directory_path() / "fakelua_selfhost_test";
    std::filesystem::remove_all(work);
    std::filesystem::create_directories(work);
    const auto c1 = work / "c1.c";
    const auto glue1 = work / "glue1.cpp";
    const auto c2 = work / "c2.c";
    const auto glue2 = work / "glue2.cpp";

    FakeluaStateGuard guard;
    State *s = guard.GetState();
    RegisterNativeFunction(s, "flua.set_exit", 0, true, [](State *st, CVar *, int) -> CVar { return NativeNil(st); });
    CompileConfig cfg;
    cfg.disable_jit[JIT_GCC] = true;
    cfg.disable_jit[JIT_INTERP] = true;
    CompileFile(s, compiler_lua.string(), cfg);

    const auto run_compiler = [&](const std::string &exe_or_empty, const std::string & /*in_c*/, const std::string &out_c, const std::string &out_glue) -> int {
        if (exe_or_empty.empty()) {
            s->SetProgramArgs({
                compiler_lua.string(),
                out_c,
                out_glue,
                runtime_hdr.string(),
            });
            int ret = 0;
            Call(s, JIT_TCC, "main.init", ret);
            return ret;
        }
        // AOT compiler_v1：位置参数 <in> <out> [glue] [runtime-hdr]
        return RunShell(Q(exe_or_empty) + " " + Q(compiler_lua.string()) + " " + Q(out_c) + " " + Q(out_glue) + " " +
                        Q(runtime_hdr.string()));
    };

    ASSERT_EQ(run_compiler("", "", c1.string(), glue1.string()), 0);
    ASSERT_TRUE(std::filesystem::exists(c1)) << "C1 not generated";
    ASSERT_TRUE(std::filesystem::exists(glue1)) << "glue1 not generated";
    const std::string c1_text = ReadFile(c1);

    const auto exe1 = work / "compiler_v1";
    ASSERT_TRUE(BuildExe(c1, glue1, exe1, deps, work)) << "linking compiler_v1 failed";

    ASSERT_EQ(run_compiler(exe1.string(), "", c2.string(), glue2.string()), 0) << "compiler_v1 failed to compile itself";
    ASSERT_TRUE(std::filesystem::exists(c2));
    const std::string c2_text = ReadFile(c2);

    ASSERT_EQ(c1_text.size(), c2_text.size()) << "fixed point size mismatch";
    if (c1_text != c2_text) {
        size_t i = 0;
        while (i < c1_text.size() && c1_text[i] == c2_text[i]) ++i;
        FAIL() << "generated C differs at byte " << i << "\nC1: ..." << c1_text.substr(i > 80 ? i - 80 : 0, 200)
               << "\nC2: ..." << c2_text.substr(i > 80 ? i - 80 : 0, 200);
    }
    EXPECT_EQ(ReadFile(glue1), ReadFile(glue2)) << "glue output differs";

    // 行为验证：exe1 编译一个样例程序（argv + set_exit），链接后运行核对输出与退出码
    const auto sample = work / "sample.lua";
    ASSERT_TRUE(WriteFile(sample, R"(package "main"
function init()
  local total = 0
  for i = 1, 4 do
    total = total + i
  end
  local a = flua.args()
  local argc2 = os.argc()
  local a1 = os.argv(1)
  print("TOTAL", total, "argc", #a, a[1], "osargc", argc2, "osargv1", a1)
  flua.set_exit(7)
  return 0
end
function fini()
  print("FINI")
  return 0
end
)"));
    const auto sample_c = work / "sample.c";
    const auto sample_glue = work / "sample_glue.cpp";
    {
        ASSERT_EQ(RunShell(Q(exe1.string()) + " " + Q(sample.string()) + " " + Q(sample_c.string()) + " " +
                           Q(sample_glue.string()) + " " + Q(runtime_hdr.string())),
                  0)
            << "compiler_v1 failed on sample";
    }
    const auto sample_exe = work / "sample_exe";
    ASSERT_TRUE(BuildExe(sample_c, sample_glue, sample_exe, deps, work)) << "linking sample failed";
    const auto out_file = work / "sample_out.txt";
    const int code = RunShell(Q(sample_exe.string()) + " hello > " + Q(out_file.string()) + " 2>&1");
    EXPECT_EQ(code, 7);
    const std::string out = ReadFile(out_file);
    EXPECT_NE(out.find("TOTAL\t10\targc\t1\thello\tosargc\t1\tosargv1\thello"), std::string::npos) << out;
    EXPECT_NE(out.find("FINI"), std::string::npos) << out;
}

#endif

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

