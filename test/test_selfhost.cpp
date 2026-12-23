// Selfhost 差分与不动点测试（原 test_selfhost_lexer / test_selfhost_compiler / test_selfhost_parity）：
// Stage 1：纯 Lua 词法分析器（selfhost/src/lexer.lua）对 test/lua 全语料的 token 流必须与
//          C++ flex 版本（MyFlexer）逐 token 一致（种类、文本值、起止行列）；词法错误
//          的文件比对错误关键短语。
// Stage 2：自举不动点（仅静态构建）——种子运行 selfhost/src/ 多文件编译器编译自身 → c1_dir+glue，
//          链出 compiler_v1 再编译同一源码目录 → c2_dir，要求各单元 C 与胶水逐字节一致，且样例行为正确。
// Stage 2+：全语料差分——同一全新 State 下逐文件比对种子 CompileFile 与纯 Lua 编译器的
//          接受/拒绝结论；双双拒绝时比对错误类别。两边环境刻意相同（默认注册表 /
//          核对过的内置符号表），单元测试额外注册的宿主符号两边都不给。
#include "compile/bison/parser.h"
#include "compile/my_flexer.h"
#include "compile/selfhost_client.h"
#include "fakelua.h"
#include "native/runtime/native_runtime.h"
#include "interp/interpreter.h"
#include "interp/opcode.h"
#include "jit/code_binding.h"
#include "jit/vm.h"
#include "jit/vm_function.h"
#include "state/state.h"
#include "var/var.h"
#include "gtest/gtest.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include <regex>
#include <algorithm>
#include <cstring>
#include <cmath>
#include <ctime>
#include <cstdio>
#include <libtcc.h>
#include <map>
#include <set>
#include <iostream>

#if !defined(_WIN32) && !FAKELUA_BUILD_SHARED
#include <sys/wait.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <signal.h>
#include <unistd.h>
#endif

namespace {

using namespace fakelua;

void CompileSelfhostDir(State *s, const std::filesystem::path &src_dir, const CompileConfig &cfg) {
    std::vector<std::filesystem::path> files;
    for (const auto &entry: std::filesystem::directory_iterator(src_dir)) {
        if (entry.is_regular_file() && entry.path().extension() == ".lua") {
            files.push_back(entry.path());
        }
    }
    std::sort(files.begin(), files.end());
    ASSERT_FALSE(files.empty()) << "no .lua files under " << src_dir;
    for (const auto &f: files) {
        CompileFile(s, f.string(), cfg);
    }
}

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

bool BuildExe(const std::filesystem::path &cfile_or_dir, const std::filesystem::path &gluecpp,
              const std::filesystem::path &outexe, const Deps &deps, const std::filesystem::path &work) {
    const char *env_cc = std::getenv("FAKELUA_CC");
    const char *env_cxx = std::getenv("FAKELUA_CXX");
    const std::string cc = env_cc && *env_cc ? env_cc : "gcc";
    const std::string cxx = env_cxx && *env_cxx ? env_cxx : "g++";
    std::vector<std::filesystem::path> cfiles;
    if (std::filesystem::is_directory(cfile_or_dir)) {
        for (const auto &entry: std::filesystem::directory_iterator(cfile_or_dir)) {
            if (entry.is_regular_file() && entry.path().extension() == ".c") {
                cfiles.push_back(entry.path());
            }
        }
        std::sort(cfiles.begin(), cfiles.end());
    } else {
        cfiles.push_back(cfile_or_dir);
    }
    if (cfiles.empty()) return false;
    std::vector<std::filesystem::path> objs;
    objs.reserve(cfiles.size());
    for (size_t i = 0; i < cfiles.size(); ++i) {
        const auto obj = work / ("unit_" + std::to_string(i) + ".o");
        if (RunShell(cc + " -O1 -DFAKELUA_JIT_TYPE=1 -c " + Q(cfiles[i].string()) + " -o " + Q(obj.string())) != 0) return false;
        objs.push_back(obj);
    }
    const auto glue_o = work / "glue.o";
    {
        std::string cmd = cxx + " -O1 -std=c++23";
        for (const auto &d: deps.defines) cmd += " -D" + d;
        for (const auto &d: deps.include_dirs) cmd += " -I" + Q(d);
        cmd += " -c " + Q(gluecpp.string()) + " -o " + Q(glue_o.string());
        if (RunShell(cmd) != 0) return false;
    }
    {
        std::string cmd = cxx + " -O1 -pthread " + Q(glue_o.string());
        for (const auto &o: objs) cmd += " " + Q(o.string());
        cmd += " -Wl,--start-group";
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
    const std::filesystem::path lexer_lua = root / "selfhost" / "src" / "lexer.lua";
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
    // selfhost/src/embedded_runtime.lua 约 450KB，token dump 会超过 HeapAllocator 单块 1MB 上限；语料覆盖不依赖它。
    std::sort(files.begin(), files.end());
    ASSERT_FALSE(files.empty());

    int checked = 0;
    int error_files = 0;
    int skipped_large = 0;
    for (const auto &path: files) {
        const auto sz = std::filesystem::file_size(path);
        if (sz > 200000) {
            ++skipped_large;
            continue;
        }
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
    (void) skipped_large;
}

#if !defined(_WIN32) && !FAKELUA_BUILD_SHARED

TEST(selfhost_compiler, byte_identical_fixed_point) {
    const std::filesystem::path root = SELFHOST_ROOT;
    const std::filesystem::path compiler_dir = root / "selfhost" / "src";
    const std::filesystem::path runtime_hdr = root / "src" / "compile" / "c_runtime_cov.h";
    ASSERT_TRUE(std::filesystem::is_directory(compiler_dir)) << compiler_dir;
    ASSERT_TRUE(std::filesystem::exists(runtime_hdr)) << runtime_hdr;

    const Deps deps = LoadDeps(ExeDir() / "fakelua_aot_deps.txt");
    ASSERT_FALSE(deps.libraries.empty()) << "fakelua_aot_deps.txt missing next to unit_tests (static build required)";

    const auto work = std::filesystem::temp_directory_path() / "fakelua_selfhost_test";
    std::filesystem::remove_all(work);
    std::filesystem::create_directories(work);
    const auto c1_dir = work / "c1_dir";
    const auto glue1 = work / "glue1.cpp";
    const auto c2_dir = work / "c2_dir";
    const auto glue2 = work / "glue2.cpp";

    FakeluaStateGuard guard;
    State *s = guard.GetState();
    RegisterNativeFunction(s, "flua.set_exit", 0, true, [](State *st, CVar *, int) -> CVar { return NativeNil(st); });
    CompileConfig cfg;
    cfg.disable_jit[JIT_GCC] = true;
    cfg.disable_jit[JIT_INTERP] = true;
    CompileSelfhostDir(s, compiler_dir, cfg);

    const auto run_compiler = [&](const std::string &exe_or_empty, const std::string &out_dir, const std::string &out_glue) -> int {
        if (exe_or_empty.empty()) {
            s->SetProgramArgs({
                compiler_dir.string(),
                out_dir,
                out_glue,
                runtime_hdr.string(),
            });
            int ret = 0;
            Call(s, JIT_TCC, "main.init", ret);
            return ret;
        }
        return RunShell(Q(exe_or_empty) + " " + Q(compiler_dir.string()) + " " + Q(out_dir) + " " + Q(out_glue) + " " +
                        Q(runtime_hdr.string()));
    };

    ASSERT_EQ(run_compiler("", c1_dir.string(), glue1.string()), 0);
    ASSERT_TRUE(std::filesystem::is_directory(c1_dir)) << "c1_dir not generated";
    ASSERT_TRUE(std::filesystem::exists(glue1)) << "glue1 not generated";

    const auto exe1 = work / "compiler_v1";
    ASSERT_TRUE(BuildExe(c1_dir, glue1, exe1, deps, work)) << "linking compiler_v1 failed";

    ASSERT_EQ(run_compiler(exe1.string(), c2_dir.string(), glue2.string()), 0) << "compiler_v1 failed to compile itself";
    ASSERT_TRUE(std::filesystem::is_directory(c2_dir));

    auto list_c_files = [](const std::filesystem::path &d) {
        std::vector<std::string> names;
        for (const auto &e: std::filesystem::directory_iterator(d)) {
            if (e.is_regular_file() && e.path().extension() == ".c") {
                names.push_back(e.path().filename().string());
            }
        }
        std::sort(names.begin(), names.end());
        return names;
    };
    const auto c1_names = list_c_files(c1_dir);
    const auto c2_names = list_c_files(c2_dir);
    ASSERT_FALSE(c1_names.empty());
    ASSERT_EQ(c1_names, c2_names) << "fixed point unit file list mismatch";
    for (const auto &name: c1_names) {
        const std::string t1 = ReadFile(c1_dir / name);
        const std::string t2 = ReadFile(c2_dir / name);
        ASSERT_EQ(t1.size(), t2.size()) << "fixed point size mismatch in " << name;
        if (t1 != t2) {
            size_t i = 0;
            while (i < t1.size() && t1[i] == t2[i]) ++i;
            FAIL() << "generated C differs in " << name << " at byte " << i
                   << "\nC1: ..." << t1.substr(i > 80 ? i - 80 : 0, 200)
                   << "\nC2: ..." << t2.substr(i > 80 ? i - 80 : 0, 200);
        }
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

    // Lua 编译器侧：编译一次 selfhost/src/ 各模块 + parity harness 后反复调用 compile_check
    FakeluaStateGuard lua_guard;
    State *lua_state = lua_guard.GetState();
    {
        CompileConfig cfg;
        cfg.disable_jit[JIT_GCC] = true;
        cfg.disable_jit[JIT_INTERP] = true;
        CompileSelfhostDir(lua_state, root / "selfhost" / "src", cfg);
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


#if !defined(_WIN32) && !FAKELUA_BUILD_SHARED

namespace {

std::string SeedGenerateC(const std::filesystem::path &lua_path) {
    FakeluaStateGuard guard;
    State *s = guard.GetState();
    CompileConfig cfg;
    cfg.aot_mode = true;
    cfg.record_c_code = true;
    cfg.disable_jit[JIT_GCC] = true;
    cfg.disable_jit[JIT_INTERP] = true;
    cfg.disable_jit[JIT_TCC] = true;
    CompileFile(s, lua_path.string(), cfg);
    auto c = GetLastGeneratedCCode(s);
    if (c.empty()) c = GetLastRecordedCCode(s);
    return c;
}


// ---------------------------------------------------------------------------
// test/lua 全语料运行期差分：种子（TCC JIT）编译并调用文件内全部零参顶层函数，
// 与自举编译器（AOT compiler_v1）生成的 C 经 libtcc 内存编译后加载运行的结果逐项比对。
//
// 不排除任何 test/lua 文件：全部 1084 个 .lua 都参与。种子与自举都拒绝编译的文件计入
// both_reject（前端一致性已由 corpus_matches_seed_frontend 覆盖）。
// 仅做两类与编译器语义无关的归一化：
//   1. 指针地址：返回 table/function/userdata 时 ToString 打印对象地址（如 table(0x...)），
//      两边分配地址天然不同；
//   2. 宿主原生 stacktrace 帧：pcall 返回的错误串里附带 C++ 原生栈，帧的符号形式取决于
//      代码位于宿主可执行文件（TCC 内存）还是独立映像，地址也不同。
// 插件（log/crypto/... 的 libfakelua_*.so）由宿主按可执行文件目录 ../lib 查找，
// 因此测试进程须从 build/bin 启动（CTest 即如此）；mysql/redis/net/http 等依赖外部服务的
// 用例在无服务时两边同样报错，仍参与比对。
// timer/test_timer_reenter.lua 依赖 0.5s 墙钟窗口内 runtime.tick 的调度次数，机器高负载时
// 任一侧都可能偶发失败；该文件不一致时重跑至多 2 次，仍不一致才判失败。
// ---------------------------------------------------------------------------

struct CorpusEntry {
    std::string name;
    int nparams = 0;
    bool vararg = false;
};

std::string CorpusPackageOf(const std::string &src) {
    std::smatch m;
    if (std::regex_search(src, m, std::regex(R"re((?:^|\n)[ \t]*package[ \t]*(?:\(\s*)?"([^"]+)")re"))) return m[1].str();
    if (std::regex_search(src, m, std::regex(R"re((?:^|\n)[ \t]*package[ \t]*=[ \t]*"([^"]+)")re"))) return m[1].str();
    return "";
}

std::vector<CorpusEntry> CorpusEntriesOf(const std::string &src) {
    std::vector<CorpusEntry> out;
    std::regex re(R"re((?:^|\n)function[ \t]+([A-Za-z_][A-Za-z0-9_.]*)[ \t]*\(([^)]*)\))re");
    for (std::sregex_iterator it(src.begin(), src.end(), re), end; it != end; ++it) {
        const std::string params = (*it)[2].str();
        CorpusEntry e;
        e.name = (*it)[1].str();
        if (params.find_first_not_of(" \t\r\n") != std::string::npos) {
            e.nparams = 1 + static_cast<int>(std::count(params.begin(), params.end(), ','));
        }
        e.vararg = params.find("...") != std::string::npos;
        out.push_back(e);
    }
    std::sort(out.begin(), out.end(), [](const CorpusEntry &a, const CorpusEntry &b) { return a.name < b.name; });
    out.erase(std::unique(out.begin(), out.end(), [](const CorpusEntry &a, const CorpusEntry &b) { return a.name == b.name; }), out.end());
    return out;
}

std::string CorpusOneLine(std::string m) {
    for (char &c: m) {
        if (c == '\n' || c == '\r') c = ' ';
    }
    return m;
}

std::string CorpusCallEntries(State *s, JITType jt, const std::string &pkg, const std::vector<CorpusEntry> &es) {
    std::ostringstream out;
    for (const auto &e: es) {
        std::string q = (pkg.empty() || pkg == "main") ? e.name : pkg + "." + e.name;
        if (e.name.find('.') != std::string::npos) q = e.name;
        out << e.name << "(" << e.nparams << (e.vararg ? "+" : "") << ")=";
        if (e.nparams != 0 || e.vararg) {
            out << "skip-args\n";
            continue;
        }
        try {
            CVar ret;
            Call(s, jt, q, ret);
            out << "ok:" << AsVar(ret).ToString(true, true);
        } catch (const std::exception &ex) {
            out << "err:" << CorpusOneLine(ex.what());
        }
        out << "\n";
    }
    return out.str();
}

std::string CorpusSeedRun(const std::string &path) {
    FakeluaStateGuard guard;
    State *s = guard.GetState();
    SetDebugLogLevel(s, 0);
    CompileConfig cfg;
    cfg.disable_jit[JIT_GCC] = true;
    cfg.disable_jit[JIT_INTERP] = true;
    try {
        CompileFile(s, path, cfg);
    } catch (const std::exception &e) {
        return std::string("COMPILE_ERR:") + CorpusOneLine(e.what());
    }
    const std::string src = ReadFile(path);
    return "COMPILED\n" + CorpusCallEntries(s, JIT_TCC, CorpusPackageOf(src), CorpusEntriesOf(src));
}

extern "C" {
typedef struct CorpusAotFunction {
    const char *lua_name;
    const void *addr;
    int params_count;
    int is_vararg;
} CorpusAotFunction;
}

// 用 libtcc 把自举编译器生成的 C 编译到内存并返回 TCCState（失败返回 nullptr）。
void *CorpusHostMemchr(const void *s, int c, size_t n) {
    return const_cast<void *>(std::memchr(s, c, n));
}

extern "C" int fakelua_tcc_builtin_clzll(unsigned long long x);
extern "C" int fakelua_tcc_builtin_clzl(unsigned long x);
extern "C" int fakelua_tcc_builtin_clz(unsigned int x);
#if defined(__x86_64__) && !defined(_WIN32)
extern "C" void *__va_arg(void *ap, int arg_type, int size, int align);
#endif

TCCState *CorpusTccCompile(const std::string &cfile, std::string &err) {
    TCCState *t = tcc_new();
    if (!t) {
        err = "tcc_new failed";
        return nullptr;
    }
    // 与正式 TCCHandle 一致：freestanding TU，不搜系统头；运行时符号手工绑定。
    tcc_set_options(t, "-nostdinc");
    tcc_set_options(t, "-nostdlib");
    tcc_set_output_type(t, TCC_OUTPUT_MEMORY);
    tcc_define_symbol(t, "FAKELUA_JIT_TYPE", "0");
    if (tcc_add_file(t, cfile.c_str()) < 0) {
        err = "tcc_add_file failed";
        tcc_delete(t);
        return nullptr;
    }
    auto add = [&](const char *n, void *addr) {
        if (addr) tcc_add_symbol(t, n, addr);
    };
    add("memcpy", reinterpret_cast<void *>(memcpy));
    add("memmove", reinterpret_cast<void *>(memmove));
    add("memset", reinterpret_cast<void *>(memset));
    add("memcmp", reinterpret_cast<void *>(memcmp));
    add("memchr", reinterpret_cast<void *>(CorpusHostMemchr));
    add("strlen", reinterpret_cast<void *>(strlen));
    add("strcmp", reinterpret_cast<void *>(strcmp));
    add("strncmp", reinterpret_cast<void *>(strncmp));
    add("snprintf", reinterpret_cast<void *>(snprintf));
    add("sprintf", reinterpret_cast<void *>(sprintf));
    add("abort", reinterpret_cast<void *>(abort));
    add("malloc", reinterpret_cast<void *>(malloc));
    add("calloc", reinterpret_cast<void *>(calloc));
    add("realloc", reinterpret_cast<void *>(realloc));
    add("free", reinterpret_cast<void *>(free));
    add("abs", reinterpret_cast<void *>(static_cast<int (*)(int)>(abs)));
    add("labs", reinterpret_cast<void *>(static_cast<long (*)(long)>(labs)));
    add("llabs", reinterpret_cast<void *>(static_cast<long long (*)(long long)>(llabs)));
    add("rand", reinterpret_cast<void *>(rand));
    add("srand", reinterpret_cast<void *>(srand));
    add("time", reinterpret_cast<void *>(time));
    add("clock", reinterpret_cast<void *>(clock));
    add("floor", reinterpret_cast<void *>(static_cast<double (*)(double)>(floor)));
    add("ceil", reinterpret_cast<void *>(static_cast<double (*)(double)>(ceil)));
    add("fabs", reinterpret_cast<void *>(static_cast<double (*)(double)>(fabs)));
    add("fmod", reinterpret_cast<void *>(static_cast<double (*)(double, double)>(fmod)));
    add("pow", reinterpret_cast<void *>(static_cast<double (*)(double, double)>(pow)));
    add("sqrt", reinterpret_cast<void *>(static_cast<double (*)(double)>(sqrt)));
    add("sin", reinterpret_cast<void *>(static_cast<double (*)(double)>(sin)));
    add("cos", reinterpret_cast<void *>(static_cast<double (*)(double)>(cos)));
    add("tan", reinterpret_cast<void *>(static_cast<double (*)(double)>(tan)));
    add("sinh", reinterpret_cast<void *>(static_cast<double (*)(double)>(sinh)));
    add("cosh", reinterpret_cast<void *>(static_cast<double (*)(double)>(cosh)));
    add("tanh", reinterpret_cast<void *>(static_cast<double (*)(double)>(tanh)));
    add("asin", reinterpret_cast<void *>(static_cast<double (*)(double)>(asin)));
    add("acos", reinterpret_cast<void *>(static_cast<double (*)(double)>(acos)));
    add("atan", reinterpret_cast<void *>(static_cast<double (*)(double)>(atan)));
    add("atan2", reinterpret_cast<void *>(static_cast<double (*)(double, double)>(atan2)));
    add("exp", reinterpret_cast<void *>(static_cast<double (*)(double)>(exp)));
    add("log", reinterpret_cast<void *>(static_cast<double (*)(double)>(log)));
    add("log2", reinterpret_cast<void *>(static_cast<double (*)(double)>(log2)));
    add("log10", reinterpret_cast<void *>(static_cast<double (*)(double)>(log10)));
    add("modf", reinterpret_cast<void *>(static_cast<double (*)(double, double *)>(modf)));
    add("ldexp", reinterpret_cast<void *>(static_cast<double (*)(double, int)>(ldexp)));
    add("frexp", reinterpret_cast<void *>(static_cast<double (*)(double, int *)>(frexp)));
    add("trunc", reinterpret_cast<void *>(static_cast<double (*)(double)>(trunc)));
    add("round", reinterpret_cast<void *>(static_cast<double (*)(double)>(round)));
#if defined(__x86_64__) && !defined(_WIN32)
    add("__va_arg", reinterpret_cast<void *>(__va_arg));
#endif
    add("__builtin_clzll", reinterpret_cast<void *>(fakelua_tcc_builtin_clzll));
    add("__builtin_clzl", reinterpret_cast<void *>(fakelua_tcc_builtin_clzl));
    add("__builtin_clz", reinterpret_cast<void *>(fakelua_tcc_builtin_clz));
    static const char *kSyms[] = {
            "FakeluaAlloc", "FakeluaThrowError", "FakeluaThrowSpec", "FakeluaCallByName", "FakeluaCallByNameCached",
            "FakeluaCallNativeCached", "FlEvalLoadClosure", "FakeluaInterpCall", "FakeluaAllocMultiCVar",
            "FakeluaSetMultiCVarElement", "FakeluaJitContextPush", "FakeluaJitContextPop", "FakeluaLogLua", "GetLogLevel",
            "FlEnsureNativeSpecSnapshot", "FakeluaRegisterLuaLoc", "FakeluaRegisterFnMap", "FakeluaPromoteConstBoxValue",
            "FlHostStringLower", "FlHostStringUpper", "FlHostStringReverse",
            "__divdi3", "__udivdi3", "__moddi3", "__umoddi3", "__floatdidf", "__floatdisf", "__fixdfdi", "__fixunsdfdi",
            "__fixsfdi", "__fixunssfdi", "__floatundidf", "__floatundisf", "__floatundixf",
    };
    for (const char *n: kSyms) {
        add(n, dlsym(RTLD_DEFAULT, n));
    }
    if (tcc_relocate(t) < 0) {
        err = "tcc_relocate failed";
        tcc_delete(t);
        return nullptr;
    }
    return t;
}

std::string CorpusSelfRun(const std::string &cfile, const std::string &path) {
    std::string err;
    TCCState *t = CorpusTccCompile(cfile, err);
    if (!t) return "TCC_ERR:" + err;
    auto *manifest = static_cast<const CorpusAotFunction *>(tcc_get_symbol(t, "__fakelua_aot_manifest"));
    auto *cnt = static_cast<const unsigned int *>(tcc_get_symbol(t, "__fakelua_aot_manifest_count"));
    void *bind = tcc_get_symbol(t, "__fakelua_bind");
    if (!manifest || !cnt || !bind) {
        tcc_delete(t);
        return "TCC_ERR:missing manifest/bind symbol";
    }
    FakeluaStateGuard guard;
    State *s = guard.GetState();
    SetDebugLogLevel(s, 0);
    std::string res = "COMPILED\n";
    try {
        BindGeneratedCode(bind, s, JIT_TCC, path);
        const void *init_addr = nullptr;
        for (unsigned i = 0; i < *cnt; ++i) {
            const auto &e = manifest[i];
            s->GetVM().RegisterFunction(VmFunction(e.lua_name, e.params_count, JIT_TCC, const_cast<void *>(e.addr), JITHandlePtr{}, e.is_vararg != 0));
            if (!std::strcmp(e.lua_name, "__fakelua_init")) init_addr = e.addr;
        }
        if (init_addr) {
            State::ConstAllocScope c(s);
            inter::DispatchCall(s, const_cast<void *>(init_addr), nullptr, 0, JIT_TCC);
        }
    } catch (const std::exception &e) {
        return std::string("INIT_ERR:") + CorpusOneLine(e.what());
    }
    const std::string src = ReadFile(path);
    res += CorpusCallEntries(s, JIT_TCC, CorpusPackageOf(src), CorpusEntriesOf(src));
    // 故意不释放 TCCState：闭包可能仍引用其中代码
    return res;
}

// 在子进程里执行 fn（隔离崩溃/超时/全局状态），结果经文件回传。
template<class F>
std::string CorpusInChild(const std::string &outf, int timeout_s, F fn) {
    std::filesystem::remove(outf);
    const pid_t pid = fork();
    if (pid == 0) {
        const int dn = open("/dev/null", O_WRONLY);
        dup2(dn, 1);
        dup2(dn, 2);
        alarm(static_cast<unsigned>(timeout_s));
        std::string r;
        try {
            r = fn();
        } catch (const std::exception &e) {
            r = std::string("EXC:") + e.what();
        } catch (...) {
            r = "EXC:unknown";
        }
        std::ofstream(outf, std::ios::binary) << r;
        std::cout.flush();
        _exit(0);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    if (WIFSIGNALED(status)) return std::string("SIGNAL:") + strsignal(WTERMSIG(status));
    if (!std::filesystem::exists(outf)) return "NO_RESULT";
    return ReadFile(outf);
}

// 归一化：对象指针地址、宿主原生 stacktrace 帧（见上方说明）。
// 注意 CorpusOneLine 会把换行压成空格，原生帧常落在同一行的 "stacktrace:" 之后，
// 不能只按行首匹配 "N# "；因此逐行裁掉该行的 stacktrace 尾部。
std::string CorpusNormalize(const std::string &in) {
    std::string s = std::regex_replace(in, std::regex(R"re(\b(table|function|userdata|thread)(\([^")]*)?\(0x[0-9a-fA-F]+\))re"), "$1(0xADDR)");
    std::istringstream iss(s);
    std::ostringstream out;
    std::string line;
    while (std::getline(iss, line)) {
        if (std::regex_search(line, std::regex(R"re(^\s*[0-9]+# )re"))) {
            out << " <native-frame>\n";
            continue;
        }
        // 去掉本行 C++ 原生栈（含地址）；保留 Lua 侧 "stack traceback:" 语义帧。
        line = std::regex_replace(line, std::regex(R"re(\s*stacktrace:\s*.*)re"), " stacktrace: <native>");
        // 防御：行中残留的 " N# ... [0x...]" 帧
        line = std::regex_replace(line, std::regex(R"re( \d+# [^\[]*\[[^\]]*\])re"), " <native-frame>");
        // 防御：裸指针地址（对象 ToString / 帧尾巴）
        line = std::regex_replace(line, std::regex(R"re(0x[0-9a-fA-F]+)re"), "0xADDR");
        out << line << "\n";
    }
    return out.str();
}

} // namespace

TEST(selfhost_spec, math_param_clones_emit_and_run) {
    const std::filesystem::path root = SELFHOST_ROOT;
    const std::filesystem::path compiler_dir = root / "selfhost" / "src";
    const std::filesystem::path runtime_hdr = root / "src" / "compile" / "c_runtime_cov.h";
    const Deps deps = LoadDeps(ExeDir() / "fakelua_aot_deps.txt");
    ASSERT_FALSE(deps.libraries.empty());

    const auto work = std::filesystem::temp_directory_path() / "fakelua_selfhost_math_spec";
    std::filesystem::remove_all(work);
    std::filesystem::create_directories(work);

    const auto src = work / "fib.lua";
    ASSERT_TRUE(WriteFile(src, R"(package "main"
function fib(n)
  if n < 2 then return n end
  return fib(n - 1) + fib(n - 2)
end
function init()
  print(fib(10))
  flua.set_exit(0)
  return 0
end
function update() return 0 end
function fini() return 0 end
)"));

    // Seed C emission
    const std::string seed_c = SeedGenerateC(src);
    ASSERT_NE(seed_c.find("flua_fn_fib_0"), std::string::npos) << "seed missing int math clone";
    ASSERT_NE(seed_c.find("flua_fn_fib_1"), std::string::npos) << "seed missing float math clone";
    ASSERT_NE(seed_c.find("flua_fn_fib__dyn"), std::string::npos) << "seed missing dyn fallback";
    ASSERT_NE(seed_c.find("flua_spec_idx"), std::string::npos) << "seed missing dispatcher index";

    // Build selfhost compiler once
    FakeluaStateGuard guard;
    State *s = guard.GetState();
    RegisterNativeFunction(s, "flua.set_exit", 0, true, [](State *st, CVar *, int) -> CVar { return NativeNil(st); });
    CompileConfig cfg;
    cfg.disable_jit[JIT_GCC] = true;
    cfg.disable_jit[JIT_INTERP] = true;
    CompileSelfhostDir(s, compiler_dir, cfg);
    const auto c_compiler = work / "compiler_c";
    const auto glue_compiler = work / "compiler_glue.cpp";
    s->SetProgramArgs({compiler_dir.string(), c_compiler.string(), glue_compiler.string(), runtime_hdr.string()});
    int ret = 0;
    Call(s, JIT_TCC, "main.init", ret);
    ASSERT_EQ(ret, 0);
    const auto compiler_exe = work / "compiler_v1";
    ASSERT_TRUE(BuildExe(c_compiler, glue_compiler, compiler_exe, deps, work));

    const auto self_c = work / "fib_self.c";
    const auto self_glue = work / "fib_self_glue.cpp";
    ASSERT_EQ(RunShell(Q(compiler_exe.string()) + " " + Q(src.string()) + " " + Q(self_c.string()) + " " +
                       Q(self_glue.string()) + " " + Q(runtime_hdr.string())),
              0);
    const std::string self_text = ReadFile(self_c);
    ASSERT_NE(self_text.find("flua_fn_fib_0"), std::string::npos) << "selfhost missing int math clone";
    ASSERT_NE(self_text.find("flua_fn_fib_1"), std::string::npos) << "selfhost missing float math clone";
    ASSERT_NE(self_text.find("flua_fn_fib__dyn"), std::string::npos) << "selfhost missing dyn fallback";
    ASSERT_NE(self_text.find("flua_spec_idx"), std::string::npos) << "selfhost missing dispatcher index";

    // Runtime: seed vs selfhost AOT executables
    ASSERT_TRUE(WriteFile(work / "fib_seed.c", seed_c));
    // Seed aot C needs glue - produce via flua --aot keep? Use selfhost glue template from compiler_exe path:
    // Re-generate seed via building with flua --aot_out is heavier; instead compile seed lua with same
    // selfhost-built compiler is wrong. Use dump: write seed C and reuse self_glue only if compatible.
    // Safer: build seed exe via flua --aot_out.
    const auto seed_exe = work / "fib_seed_exe";
    ASSERT_EQ(RunShell(Q((ExeDir() / "flua").string()) + " --aot_out=" + Q(seed_exe.string()) + " " + Q(src.string())), 0)
        << "seed aot fib failed";
    const auto self_exe = work / "fib_self_exe";
    ASSERT_TRUE(BuildExe(self_c, self_glue, self_exe, deps, work));

    const auto seed_out = work / "fib_seed_out.txt";
    const auto self_out = work / "fib_self_out.txt";
    ASSERT_EQ(RunShell(Q(seed_exe.string()) + " > " + Q(seed_out.string()) + " 2>&1"), 0);
    ASSERT_EQ(RunShell(Q(self_exe.string()) + " > " + Q(self_out.string()) + " 2>&1"), 0);
    const std::string so = ReadFile(seed_out);
    const std::string sh = ReadFile(self_out);
    EXPECT_NE(so.find("55"), std::string::npos) << so;
    EXPECT_NE(sh.find("55"), std::string::npos) << sh;
}

TEST(selfhost_spec, table_struct_spec_emit_and_run) {
    const std::filesystem::path root = SELFHOST_ROOT;
    const std::filesystem::path compiler_dir = root / "selfhost" / "src";
    const std::filesystem::path runtime_hdr = root / "src" / "compile" / "c_runtime_cov.h";
    const Deps deps = LoadDeps(ExeDir() / "fakelua_aot_deps.txt");
    ASSERT_FALSE(deps.libraries.empty());

    const auto work = std::filesystem::temp_directory_path() / "fakelua_selfhost_table_spec";
    std::filesystem::remove_all(work);
    std::filesystem::create_directories(work);

    const auto src = work / "tbl.lua";
    ASSERT_TRUE(WriteFile(src, R"(package "main"
function init()
  local t = { x = 1, y = 2 }
  print(t.x + t.y)
  flua.set_exit(0)
  return 0
end
function update() return 0 end
function fini() return 0 end
)"));

    const std::string seed_c = SeedGenerateC(src);
    ASSERT_NE(seed_c.find("typedef struct flua_spec_"), std::string::npos);
    ASSERT_NE(seed_c.find("SET_TABLE_SPEC"), std::string::npos);
    ASSERT_NE(seed_c.find("flua_spec_09bc59f385567a6c"), std::string::npos) << "seed FNV name mismatch";

    FakeluaStateGuard guard;
    State *s = guard.GetState();
    RegisterNativeFunction(s, "flua.set_exit", 0, true, [](State *st, CVar *, int) -> CVar { return NativeNil(st); });
    CompileConfig cfg;
    cfg.disable_jit[JIT_GCC] = true;
    cfg.disable_jit[JIT_INTERP] = true;
    CompileSelfhostDir(s, compiler_dir, cfg);
    const auto c_compiler = work / "compiler_c";
    const auto glue_compiler = work / "compiler_glue.cpp";
    s->SetProgramArgs({compiler_dir.string(), c_compiler.string(), glue_compiler.string(), runtime_hdr.string()});
    int ret = 0;
    Call(s, JIT_TCC, "main.init", ret);
    ASSERT_EQ(ret, 0);
    const auto compiler_exe = work / "compiler_v1";
    ASSERT_TRUE(BuildExe(c_compiler, glue_compiler, compiler_exe, deps, work));

    const auto self_c = work / "tbl_self.c";
    const auto self_glue = work / "tbl_self_glue.cpp";
    ASSERT_EQ(RunShell(Q(compiler_exe.string()) + " " + Q(src.string()) + " " + Q(self_c.string()) + " " +
                       Q(self_glue.string()) + " " + Q(runtime_hdr.string())),
              0);
    const std::string self_text = ReadFile(self_c);
    ASSERT_NE(self_text.find("typedef struct flua_spec_"), std::string::npos);
    ASSERT_NE(self_text.find("SET_TABLE_SPEC"), std::string::npos);
    ASSERT_NE(self_text.find("flua_spec_09bc59f385567a6c"), std::string::npos) << "selfhost FNV name mismatch vs seed";

    const auto seed_exe = work / "tbl_seed_exe";
    ASSERT_EQ(RunShell(Q((ExeDir() / "flua").string()) + " --aot_out=" + Q(seed_exe.string()) + " " + Q(src.string())), 0);
    const auto self_exe = work / "tbl_self_exe";
    ASSERT_TRUE(BuildExe(self_c, self_glue, self_exe, deps, work));

    const auto seed_out = work / "tbl_seed_out.txt";
    const auto self_out = work / "tbl_self_out.txt";
    ASSERT_EQ(RunShell(Q(seed_exe.string()) + " > " + Q(seed_out.string()) + " 2>&1"), 0);
    ASSERT_EQ(RunShell(Q(self_exe.string()) + " > " + Q(self_out.string()) + " 2>&1"), 0);
    EXPECT_NE(ReadFile(seed_out).find("3"), std::string::npos);
    EXPECT_NE(ReadFile(self_out).find("3"), std::string::npos);
}

TEST(selfhost_parity, corpus_runtime_seed_vs_selfhost) {
    const std::filesystem::path root = SELFHOST_ROOT;
    const std::filesystem::path lua_root = root / "test" / "lua";
    const std::filesystem::path compiler_dir = root / "selfhost" / "src";
    const std::filesystem::path runtime_hdr = root / "src" / "compile" / "c_runtime_cov.h";
    const Deps deps = LoadDeps(ExeDir() / "fakelua_aot_deps.txt");
    ASSERT_FALSE(deps.libraries.empty());

    std::vector<std::filesystem::path> files;
    for (const auto &entry: std::filesystem::recursive_directory_iterator(lua_root)) {
        if (entry.is_regular_file() && entry.path().extension() == ".lua") files.push_back(entry.path());
    }
    std::sort(files.begin(), files.end());
    ASSERT_GT(files.size(), 1000u);

    const auto work = std::filesystem::temp_directory_path() / "fakelua_selfhost_corpus_rt";
    std::filesystem::remove_all(work);
    std::filesystem::create_directories(work);

    // 种子 TCC 编译 selfhost/src/ 各模块并运行，产出 compiler_v1 的各单元 C，再链接成 AOT 自举编译器。
    const auto c_compiler = work / "compiler_c";
    const auto glue_compiler = work / "compiler_glue.cpp";
    {
        FakeluaStateGuard guard;
        State *s = guard.GetState();
        RegisterNativeFunction(s, "flua.set_exit", 0, true, [](State *st, CVar *, int) -> CVar { return NativeNil(st); });
        CompileConfig cfg;
        cfg.disable_jit[JIT_GCC] = true;
        cfg.disable_jit[JIT_INTERP] = true;
        CompileSelfhostDir(s, compiler_dir, cfg);
        s->SetProgramArgs({compiler_dir.string(), c_compiler.string(), glue_compiler.string(), runtime_hdr.string()});
        int ret = 0;
        Call(s, JIT_TCC, "main.init", ret);
        ASSERT_EQ(ret, 0) << "failed to emit selfhost compiler C";
    }
    const auto compiler_exe = work / "compiler_v1";
    ASSERT_TRUE(BuildExe(c_compiler, glue_compiler, compiler_exe, deps, work));

    int total = 0, both_reject = 0, matched = 0, retried_timer = 0;
    std::vector<std::string> failures;
    const auto seed_out = (work / "seed.txt").string();
    const auto self_out = (work / "self.txt").string();

    for (const auto &path: files) {
        ++total;
        const std::string rel = std::filesystem::relative(path, lua_root).generic_string();
        auto run_pair = [&](std::string &seed, std::string &self) -> bool {
            seed = CorpusInChild(seed_out, 30, [&] { return CorpusSeedRun(path.string()); });
            const bool seed_compiled = seed.rfind("COMPILED", 0) == 0;
            const auto c = work / "x.c";
            const auto g = work / "x_glue.cpp";
            std::filesystem::remove(c);
            const int rc = RunShell(Q(compiler_exe.string()) + " " + Q(path.string()) + " " + Q(c.string()) + " " + Q(g.string()) + " " +
                                    Q(runtime_hdr.string()) + " > " + Q((work / "cc.txt").string()) + " 2>&1");
            const bool self_compiled = rc == 0 && std::filesystem::exists(c);
            if (!seed_compiled && !self_compiled) {
                self = seed = "BOTH_REJECT";
                return true;
            }
            if (seed_compiled != self_compiled) {
                self = "SELF_COMPILE rc=" + std::to_string(rc);
                return false;
            }
            self = CorpusInChild(self_out, 30, [&] { return CorpusSelfRun(c.string(), path.string()); });
            return CorpusNormalize(seed) == CorpusNormalize(self);
        };
        std::string seed, self;
        bool ok = run_pair(seed, self);
        if (!ok && rel == "timer/test_timer_reenter.lua") {
            // 墙钟敏感用例：高负载下任一侧都可能偶发失败，重跑确认
            for (int attempt = 0; attempt < 2 && !ok; ++attempt) {
                ++retried_timer;
                ok = run_pair(seed, self);
            }
        }
        if (seed == "BOTH_REJECT") {
            ++both_reject;
        } else if (ok) {
            ++matched;
        } else {
            failures.push_back(rel + "\n    seed: " + seed.substr(0, 600) + "\n    self: " + self.substr(0, 600));
        }
    }

    std::ostringstream summary;
    summary << "corpus runtime: total=" << total << " both_reject=" << both_reject << " runtime_matched=" << matched
            << " mismatch=" << failures.size() << " excluded=0 timer_retries=" << retried_timer << "\n";
    RecordProperty("corpus_runtime_summary", summary.str());
    std::cout << summary.str();
    if (!failures.empty()) {
        std::ostringstream out;
        out << failures.size() << " corpus runtime mismatches:\n";
        for (size_t i = 0; i < failures.size() && i < 30; ++i) out << "  " << failures[i] << "\n";
        FAIL() << out.str();
    }
    EXPECT_EQ(both_reject + matched, total);
}


TEST(selfhost_compiler, multifile_directory_aot_and_cross_package) {
    const std::filesystem::path root = SELFHOST_ROOT;
    const std::filesystem::path compiler_dir = root / "selfhost" / "src";
    const std::filesystem::path runtime_hdr = root / "src" / "compile" / "c_runtime_cov.h";
    const Deps deps = LoadDeps(ExeDir() / "fakelua_aot_deps.txt");
    ASSERT_FALSE(deps.libraries.empty());

    const auto work = std::filesystem::temp_directory_path() / "fakelua_selfhost_multifile_aot";
    std::filesystem::remove_all(work);
    std::filesystem::create_directories(work);
    const auto proj = work / "proj";
    std::filesystem::create_directories(proj);

    // 三个 package 文件：pkga 与 pkgb 故意定义同名的 helper() 与文件级 local，
    // 验证多文件 AOT 符号隔离（static + unit prefix）以及跨包调用与 init 顺序。
    const auto f_a = proj / "a_pkga.lua";
    const auto f_b = proj / "b_pkgb.lua";
    const auto f_m = proj / "c_main.lua";
    ASSERT_TRUE(WriteFile(f_a, R"(package "pkga"
local base = 100
function helper()
    return base + 7
end
function add(x, y)
    return x + y
end
)"));
    ASSERT_TRUE(WriteFile(f_b, R"(package "pkgb"
local base = 200
function helper()
    return base + pkga.helper()
end
function compute(v)
    return pkga.add(helper(), v)
end
)"));
    ASSERT_TRUE(WriteFile(f_m, R"(package "main"
local function helper()
    return 10
end
function init()
    local ans = pkgb.compute(helper())
    print("MULTI_AOT", pkga.helper(), pkgb.helper(), ans)
    flua.set_exit(5)
    return 0
end
function fini()
    print("MULTI_FINI")
    return 0
end
)"));

    auto check_run = [&](const std::filesystem::path &exe, const std::string &tag) {
        const auto out_file = work / (tag + "_out.txt");
        const int rc = RunShell(Q(exe.string()) + " > " + Q(out_file.string()) + " 2>&1");
        EXPECT_EQ(rc, 5) << tag << "\n" << ReadFile(out_file);
        const std::string out = ReadFile(out_file);
        EXPECT_NE(out.find("MULTI_AOT\t107\t307\t317"), std::string::npos) << tag << "\n" << out;
        EXPECT_NE(out.find("MULTI_FINI"), std::string::npos) << tag << "\n" << out;
    };

    // 1. 种子 flua --aot_out 目录模式
    const auto seed_dir_exe = work / "seed_dir_exe";
    ASSERT_EQ(RunShell(Q((ExeDir() / "flua").string()) + " --aot_out=" + Q(seed_dir_exe.string()) + " " + Q(proj.string())), 0);
    check_run(seed_dir_exe, "seed_dir");

    // 2. 种子 flua --aot_out 显式多文件参数模式
    const auto seed_files_exe = work / "seed_files_exe";
    ASSERT_EQ(RunShell(Q((ExeDir() / "flua").string()) + " --aot_out=" + Q(seed_files_exe.string()) + " " +
                       Q(f_a.string()) + " " + Q(f_b.string()) + " " + Q(f_m.string())),
              0);
    check_run(seed_files_exe, "seed_files");

    // 构建自举 compiler_v1
    const auto c_compiler = work / "compiler_c";
    const auto glue_compiler = work / "compiler_glue.cpp";
    {
        FakeluaStateGuard guard;
        State *s = guard.GetState();
        RegisterNativeFunction(s, "flua.set_exit", 0, true, [](State *st, CVar *, int) -> CVar { return NativeNil(st); });
        CompileConfig cfg;
        cfg.disable_jit[JIT_GCC] = true;
        cfg.disable_jit[JIT_INTERP] = true;
        CompileSelfhostDir(s, compiler_dir, cfg);
        s->SetProgramArgs({compiler_dir.string(), c_compiler.string(), glue_compiler.string(), runtime_hdr.string()});
        int ret = 0;
        Call(s, JIT_TCC, "main.init", ret);
        ASSERT_EQ(ret, 0);
    }
    const auto compiler_exe = work / "compiler_v1";
    ASSERT_TRUE(BuildExe(c_compiler, glue_compiler, compiler_exe, deps, work));

    // 3. 自举 compiler_v1 目录模式
    const auto self_c_dir = work / "self_c_dir";
    const auto self_glue = work / "self_glue.cpp";
    ASSERT_EQ(RunShell(Q(compiler_exe.string()) + " " + Q(proj.string()) + " " + Q(self_c_dir.string()) + " " +
                       Q(self_glue.string()) + " " + Q(runtime_hdr.string())),
              0);
    const auto self_dir_exe = work / "self_dir_exe";
    ASSERT_TRUE(BuildExe(self_c_dir, self_glue, self_dir_exe, deps, work));
    check_run(self_dir_exe, "self_dir");

    // 4. 自举 compiler_v1 多 --in 参数模式
    const auto self_c_files = work / "self_c_files";
    const auto self_glue2 = work / "self_glue2.cpp";
    ASSERT_EQ(RunShell(Q(compiler_exe.string()) + " --in " + Q(f_a.string()) + " --in " + Q(f_b.string()) + " --in " +
                       Q(f_m.string()) + " --out " + Q(self_c_files.string()) + " --glue-out " + Q(self_glue2.string()) +
                       " --runtime-hdr " + Q(runtime_hdr.string())),
              0);
    const auto self_files_exe = work / "self_files_exe";
    ASSERT_TRUE(BuildExe(self_c_files, self_glue2, self_files_exe, deps, work));
    check_run(self_files_exe, "self_files");
}


TEST(selfhost_runtime, direct_run_jit_modes_lifecycle_and_cli) {
    const std::filesystem::path root = SELFHOST_ROOT;
    const std::filesystem::path compiler_dir = root / "selfhost" / "src";
    const std::filesystem::path runtime_hdr = root / "src" / "compile" / "c_runtime_cov.h";
    const Deps deps = LoadDeps(ExeDir() / "fakelua_aot_deps.txt");
    ASSERT_FALSE(deps.libraries.empty());

    const auto work = std::filesystem::temp_directory_path() / "fakelua_selfhost_runtime_cli";
    std::filesystem::remove_all(work);
    std::filesystem::create_directories(work);

    // 1. 构建单 exe 自举编译器 compiler_v1
    const auto c_compiler = work / "compiler_c";
    const auto glue_compiler = work / "compiler_glue.cpp";
    {
        FakeluaStateGuard guard;
        State *s = guard.GetState();
        RegisterNativeFunction(s, "flua.set_exit", 0, true, [](State *st, CVar *, int) -> CVar { return NativeNil(st); });
        CompileConfig cfg;
        cfg.disable_jit[JIT_GCC] = true;
        cfg.disable_jit[JIT_INTERP] = true;
        CompileSelfhostDir(s, compiler_dir, cfg);
        s->SetProgramArgs({compiler_dir.string(), c_compiler.string(), glue_compiler.string(), runtime_hdr.string()});
        int ret = 0;
        Call(s, JIT_TCC, "main.init", ret);
        ASSERT_EQ(ret, 0);
    }
    const auto compiler_exe = work / "compiler_v1";
    ASSERT_TRUE(BuildExe(c_compiler, glue_compiler, compiler_exe, deps, work));

    auto WriteText = [](const std::filesystem::path &p, const std::string &s) { std::ofstream ofs(p, std::ios::binary); ofs << s; };
    // 2. 构造多文件目录项目（含跨 package 调用、闭包 upvalue、os.args 参数透传、init/update/fini 与 flua.set_exit）
    const auto proj = work / "proj";
    std::filesystem::create_directories(proj);
    WriteText(proj / "helper.lua", R"LUA(
package "helper"
function make_acc(base)
    local total = base
    return function(delta)
        total = total + delta
        return total
    end
end
function fib(n)
    if n <= 1 then return n end
    return fib(n - 1) + fib(n - 2)
end
)LUA");
    WriteText(proj / "main.lua", R"LUA(
package "main"
function init()
    local st = new_global_obj("rt_cli_st", "state")
    st.ticks = 0
    local acc = helper.make_acc(10)
    local args = os.args()
    print("INIT", helper.fib(8), acc(5), acc(7), #args, args[1] or "none")
    return 0
end
function update()
    local st = get_global_obj("rt_cli_st")
    st.ticks = st.ticks + 1
    print("TICK", st.ticks, helper.fib(st.ticks + 4))
    if st.ticks >= 3 then
        flua.set_exit(7)
    end
    return 0
end
function fini()
    local st = get_global_obj("rt_cli_st")
    print("FINI", st.ticks)
    return 0
end
)LUA");

    const std::string expected_lifecycle =
            "INIT\t21\t15\t22\t1\targ_run\n"
            "TICK\t1\t5\n"
            "TICK\t2\t8\n"
            "TICK\t3\t13\n"
            "FINI\t3\n";
    const std::string expected_once =
            "INIT\t21\t15\t22\t1\targ_once\n"
            "FINI\t0\n";

    // 3. 验证 --jit_type=0 (TCC 内存 JIT) / 1 (GCC 内存 JIT) / 2 (纯 Lua 字节码解释器)
    //    以及 --once、--debug、--log_level=4 与种子 flua 输出及退出码逐字一致
    const std::string mod_env = "FAKELUA_MODULE_PATH=" + Q((ExeDir().parent_path() / "lib").string()) + " ";
    for (int jt = 0; jt <= 2; ++jt) {
        const auto out_life = work / ("life_" + std::to_string(jt) + ".txt");
        const int rc_life = RunShell(mod_env + Q(compiler_exe.string()) + " " + Q(proj.string()) + " arg_run --jit_type=" + std::to_string(jt) +
                                     " --log_level=4 > " + Q(out_life.string()) + " 2>/dev/null");
        EXPECT_EQ(rc_life, 7) << "jit_type=" << jt << " lifecycle exit code";
        EXPECT_EQ(ReadFile(out_life), expected_lifecycle) << "jit_type=" << jt << " lifecycle stdout";

        const auto out_once = work / ("once_" + std::to_string(jt) + ".txt");
        const int rc_once = RunShell(mod_env + Q(compiler_exe.string()) + " " + Q(proj.string()) + " arg_once --jit_type=" + std::to_string(jt) +
                                     " --once --debug --log_level=4 > " + Q(out_once.string()) + " 2>/dev/null");
        EXPECT_EQ(rc_once, 0) << "jit_type=" << jt << " --once exit code";
        EXPECT_EQ(ReadFile(out_once), expected_once) << "jit_type=" << jt << " --once stdout";
    }

    // 4. 验证 --aot_out（目录多文件 AOT 编译出独立可执行文件，--deps 指向构建产物）
    const auto aot_exe = work / "proj_aot";
    const int rc_aot = RunShell(Q(compiler_exe.string()) + " " + Q(proj.string()) + " --aot_out=" + Q(aot_exe.string()) +
                                " --deps=" + Q((ExeDir() / "fakelua_aot_deps.txt").string()) + " --debug > " +
                                Q((work / "aot.log").string()) + " 2>&1");
    ASSERT_EQ(rc_aot, 0) << ReadFile(work / "aot.log");
    const auto out_aot = work / "aot_run.txt";
    const int rc_aot_run = RunShell(mod_env + Q(aot_exe.string()) + " arg_run > " + Q(out_aot.string()) + " 2>/dev/null");
    EXPECT_EQ(rc_aot_run, 7);
    EXPECT_EQ(ReadFile(out_aot), expected_lifecycle);

    // 5. 验证 --mode=kernel 在解释器与 JIT 路径下均拒绝浮点字面量与 '/'，以及 --version
    const auto kfloat = work / "kernel_float.lua";
    WriteText(kfloat, "package \"main\"\nfunction init() local x = 1.5 return 0 end\nfunction fini() return 0 end\n");
    EXPECT_NE(RunShell(Q(compiler_exe.string()) + " " + Q(kfloat.string()) + " --mode=kernel --once --jit_type=2 --log_level=4 >/dev/null 2>&1"), 0);
    EXPECT_NE(RunShell(Q(compiler_exe.string()) + " " + Q(kfloat.string()) + " --mode=kernel --once --jit_type=0 --log_level=4 >/dev/null 2>&1"), 0);

    const auto ver_out = work / "ver.txt";
    ASSERT_EQ(RunShell(Q(compiler_exe.string()) + " --version > " + Q(ver_out.string()) + " 2>/dev/null"), 0);
    EXPECT_NE(ReadFile(ver_out).find(FAKELUA_VERSION_STRING), std::string::npos);
}

TEST(selfhost_parity, corpus_interp_bytecode_seed_vs_selfhost) {
    const std::filesystem::path root = SELFHOST_ROOT;
    const std::filesystem::path lua_root = root / "test" / "lua";
    const std::filesystem::path compiler_dir = root / "selfhost" / "src";
    const std::filesystem::path runtime_hdr = root / "src" / "compile" / "c_runtime_cov.h";
    const Deps deps = LoadDeps(ExeDir() / "fakelua_aot_deps.txt");
    ASSERT_FALSE(deps.libraries.empty());

    std::vector<std::filesystem::path> files;
    for (const auto &entry: std::filesystem::recursive_directory_iterator(lua_root)) {
        if (entry.is_regular_file() && entry.path().extension() == ".lua") files.push_back(entry.path());
    }
    std::sort(files.begin(), files.end());
    ASSERT_GT(files.size(), 1000u);

    const auto work = std::filesystem::temp_directory_path() / "fakelua_selfhost_corpus_bc";
    std::filesystem::remove_all(work);
    std::filesystem::create_directories(work);

    const auto c_compiler = work / "compiler_c";
    const auto glue_compiler = work / "compiler_glue.cpp";
    {
        FakeluaStateGuard guard;
        State *s = guard.GetState();
        RegisterNativeFunction(s, "flua.set_exit", 0, true, [](State *st, CVar *, int) -> CVar { return NativeNil(st); });
        CompileConfig cfg;
        cfg.disable_jit[JIT_GCC] = true;
        cfg.disable_jit[JIT_INTERP] = true;
        CompileSelfhostDir(s, compiler_dir, cfg);
        s->SetProgramArgs({compiler_dir.string(), c_compiler.string(), glue_compiler.string(), runtime_hdr.string()});
        int ret = 0;
        Call(s, JIT_TCC, "main.init", ret);
        ASSERT_EQ(ret, 0);
    }
    const auto compiler_exe = work / "compiler_v1";
    ASSERT_TRUE(BuildExe(c_compiler, glue_compiler, compiler_exe, deps, work));

    auto seed_interp_run = [](const std::string &path) -> std::string {
        const std::string src = ReadFile(path);
        FakeluaStateGuard guard;
        State *s = guard.GetState();
        SetDebugLogLevel(s, 0);
        CompileConfig cfg;
        cfg.disable_jit[JIT_TCC] = true;
        cfg.disable_jit[JIT_GCC] = true;
        try {
            CompileFile(s, path, cfg);
        } catch (const std::exception &e) {
            return std::string("REJECT:") + CorpusOneLine(e.what());
        }
        return "COMPILED\n" + CorpusCallEntries(s, JIT_INTERP, CorpusPackageOf(src), CorpusEntriesOf(src));
    };

    auto self_bc_run = [](const std::string &bcfile, const std::string &path) -> std::string {
        const std::string blob = ReadFile(bcfile);
        const std::string src = ReadFile(path);
        FakeluaStateGuard guard;
        State *s = guard.GetState();
        SetDebugLogLevel(s, 0);
        try {
            runtime::LoadBytecodeIntoState(s, blob, path);
        } catch (const std::exception &e) {
            return std::string("INIT_ERR:") + CorpusOneLine(e.what());
        }
        return "COMPILED\n" + CorpusCallEntries(s, JIT_INTERP, CorpusPackageOf(src), CorpusEntriesOf(src));
    };

    int total = 0, both_reject = 0, matched = 0, retried_timer = 0;
    std::vector<std::string> failures;
    const auto seed_out = (work / "seed.txt").string();
    const auto self_out = (work / "self.txt").string();

    for (const auto &path: files) {
        ++total;
        const std::string rel = std::filesystem::relative(path, lua_root).generic_string();
        auto run_pair = [&](std::string &seed, std::string &self) -> bool {
            seed = CorpusInChild(seed_out, 30, [&] { return seed_interp_run(path.string()); });
            const bool seed_compiled = seed.rfind("COMPILED", 0) == 0;
            const auto bc = work / "x.flbc";
            std::filesystem::remove(bc);
            const int rc = RunShell(Q(compiler_exe.string()) + " " + Q(path.string()) + " --bc-out=" + Q(bc.string()) +
                                    " > " + Q((work / "bc.txt").string()) + " 2>&1");
            const bool self_compiled = rc == 0 && std::filesystem::exists(bc);
            if (!seed_compiled && !self_compiled) {
                self = seed = "BOTH_REJECT";
                return true;
            }
            if (seed_compiled != self_compiled) {
                self = "SELF_BC_COMPILE rc=" + std::to_string(rc) + " " + CorpusOneLine(ReadFile(work / "bc.txt"));
                return false;
            }
            self = CorpusInChild(self_out, 30, [&] { return self_bc_run(bc.string(), path.string()); });
            return CorpusNormalize(seed) == CorpusNormalize(self);
        };
        std::string seed, self;
        bool ok = run_pair(seed, self);
        if (!ok && rel == "timer/test_timer_reenter.lua") {
            for (int attempt = 0; attempt < 2 && !ok; ++attempt) {
                ++retried_timer;
                ok = run_pair(seed, self);
            }
        }
        if (seed == "BOTH_REJECT") {
            ++both_reject;
        } else if (ok) {
            ++matched;
        } else {
            failures.push_back(rel + "\n    seed: " + seed.substr(0, 600) + "\n    self: " + self.substr(0, 600));
        }
    }

    std::ostringstream summary;
    summary << "corpus interp bytecode: total=" << total << " both_reject=" << both_reject << " runtime_matched=" << matched
            << " mismatch=" << failures.size() << " excluded=0 timer_retries=" << retried_timer << "\n";
    RecordProperty("corpus_interp_bc_summary", summary.str());
    std::cout << summary.str();
    if (!failures.empty()) {
        std::ostringstream out;
        out << failures.size() << " corpus interp bytecode mismatches:\n";
        for (size_t i = 0; i < failures.size() && i < 30; ++i) out << "  " << failures[i] << "\n";
        FAIL() << out.str();
    }
    EXPECT_EQ(both_reject + matched, total);
}

#endif // !WIN32 && !SHARED

#if !defined(_WIN32)
TEST(selfhost_client, worker_protocol_compile_errors_retry_and_shutdown) {
    auto &client = SelfhostCompilerClient::Instance();
    client.Shutdown();

    // ConfiguredCompilerPath reflects FAKELUA_SELFHOST_COMPILER env var
    const char *prev_env = std::getenv("FAKELUA_SELFHOST_COMPILER");
    const std::string saved_env = prev_env ? prev_env : "";
    ::unsetenv("FAKELUA_SELFHOST_COMPILER");
    EXPECT_EQ(SelfhostCompilerClient::ConfiguredCompilerPath(), nullptr);
    ::setenv("FAKELUA_SELFHOST_COMPILER", "", 1);
    EXPECT_EQ(SelfhostCompilerClient::ConfiguredCompilerPath(), nullptr);
    ::setenv("FAKELUA_SELFHOST_COMPILER", "/tmp/dummy_selfhost_path", 1);
    ASSERT_NE(SelfhostCompilerClient::ConfiguredCompilerPath(), nullptr);
    EXPECT_STREQ(SelfhostCompilerClient::ConfiguredCompilerPath(), "/tmp/dummy_selfhost_path");
    if (prev_env) {
        ::setenv("FAKELUA_SELFHOST_COMPILER", saved_env.c_str(), 1);
    } else {
        ::unsetenv("FAKELUA_SELFHOST_COMPILER");
    }

    const auto work = std::filesystem::temp_directory_path() / ("fakelua_sh_client_test_" + std::to_string(::getpid()));
    std::filesystem::remove_all(work);
    std::filesystem::create_directories(work);
    const auto worker_script = work / "mock_worker.py";
    const auto worker_script2 = work / "mock_worker2.py";

    const std::string script_body = R"PY(#!/usr/bin/env python3
import os, sys

stdin = sys.stdin.buffer
stdout = sys.stdout.buffer
retry_flag = sys.argv[0] + ".retried"

while True:
    line = stdin.readline()
    if not line:
        break
    line_s = line.decode("utf-8", errors="replace").strip()
    if line_s == "QUIT":
        break
    parts = line_s.split()
    if len(parts) != 6 or parts[0] != "COMPILE":
        break
    flags, mode = parts[1], parts[2]
    nlen, slen, symlen = int(parts[3]), int(parts[4]), int(parts[5])
    name = stdin.read(nlen).decode("utf-8")
    src = stdin.read(slen).decode("utf-8")
    sym = stdin.read(symlen).decode("utf-8")

    if src == "CRASH_ONCE":
        if not os.path.exists(retry_flag):
            with open(retry_flag, "w") as f:
                f.write("1")
            sys.exit(1)
        c_out = ("ok:" + flags + ":" + mode).encode()
        stdout.write(("__FLW_OK__ " + str(len(c_out)) + " 0\n").encode() + c_out)
        stdout.flush()
    elif src == "CRASH_ALWAYS":
        sys.exit(1)
    elif src == "ERR_SYNTAX":
        msg = ("fakelua error: syntax error unexpected token at " + name + ":12:3\nstacktrace:\n 0# worker").encode()
        stdout.write(("__FLW_ERR__ " + str(len(msg)) + "\n").encode() + msg)
        stdout.flush()
    elif src == "ERR_PLAIN":
        msg = b"fakelua error: plain failure without location"
        stdout.write(("__FLW_ERR__ " + str(len(msg)) + "\n").encode() + msg)
        stdout.flush()
    elif src == "ERR_TRUNC":
        stdout.write(b"__FLW_ERR__ 50\nshort")
        stdout.flush()
        sys.exit(0)
    elif src == "OK_TRUNC":
        stdout.write(b"__FLW_OK__ 50 0\nshort")
        stdout.flush()
        sys.exit(0)
    elif src == "UNEXPECTED":
        stdout.write(b"__FLW_BOGUS__ 1\n")
        stdout.flush()
        sys.exit(0)
    else:
        c_out = ("C:" + flags + ":" + mode + ":" + str(len(sym))).encode()
        b_out = b"FLBC"
        stdout.write(b"noise log line before proto\r\n")
        stdout.write(("__FLW_OK__ " + str(len(c_out)) + " " + str(len(b_out)) + "\r\n").encode() + c_out + b_out)
        stdout.flush()
)PY";

    {
        std::ofstream ofs(worker_script);
        ofs << script_body;
    }
    {
        std::ofstream ofs(worker_script2);
        ofs << script_body;
    }
    std::filesystem::permissions(worker_script, std::filesystem::perms::owner_all | std::filesystem::perms::group_exec | std::filesystem::perms::others_exec);
    std::filesystem::permissions(worker_script2, std::filesystem::perms::owner_all | std::filesystem::perms::group_exec | std::filesystem::perms::others_exec);

    // Normal C+B default mode
    CompileConfig cfg;
    auto out1 = client.Compile(worker_script.string(), "a.lua", "return 1", "sym", cfg);
    EXPECT_EQ(out1.c_code, "C:CB:default:3");
    EXPECT_EQ(out1.bc_blob, "FLBC");

    // Record-only C + Kernel mode (R flag)
    CompileConfig cfg_r;
    cfg_r.disable_jit[JIT_TCC] = true;
    cfg_r.disable_jit[JIT_GCC] = true;
    cfg_r.disable_jit[JIT_INTERP] = true;
    cfg_r.record_c_code = true;
    cfg_r.mode = CompileMode::Kernel;
    auto out_r = client.Compile(worker_script.string(), "k.lua", "return 2", "", cfg_r);
    EXPECT_EQ(out_r.c_code, "C:R:kernel:0");

    // Validate-only (V flag)
    CompileConfig cfg_v;
    cfg_v.disable_jit[JIT_TCC] = true;
    cfg_v.disable_jit[JIT_GCC] = true;
    cfg_v.disable_jit[JIT_INTERP] = true;
    auto out_v = client.Compile(worker_script.string(), "v.lua", "return 3", "", cfg_v);
    EXPECT_EQ(out_v.c_code, "C:V:default:0");

    // Syntax error with location rewrite (12:3 -> 12.3) and stacktrace stripping
    try {
        (void) client.Compile(worker_script.string(), "err.lua", "ERR_SYNTAX", "", cfg);
        FAIL() << "expected syntax error exception";
    } catch (const std::exception &e) {
        const std::string msg = e.what();
        EXPECT_NE(msg.find("syntax error unexpected token"), std::string::npos);
        EXPECT_NE(msg.find("err.lua:12.3"), std::string::npos);
        EXPECT_EQ(msg.find("0# worker"), std::string::npos);
    }

    // Plain error without location
    EXPECT_THROW((void) client.Compile(worker_script.string(), "err.lua", "ERR_PLAIN", "", cfg), std::exception);

    // Retry after worker crash once -> succeeds on attempt 1
    auto out_retry = client.Compile(worker_script.string(), "r.lua", "CRASH_ONCE", "", cfg);
    EXPECT_EQ(out_retry.c_code, "ok:CB:default");

    // Switch compiler path -> stops old worker, starts new worker
    auto out_sw = client.Compile(worker_script2.string(), "s.lua", "return 4", "", cfg);
    EXPECT_EQ(out_sw.c_code, "C:CB:default:0");

    // Truncated ERR, truncated OK, unexpected response, persistent crash
    EXPECT_THROW((void) client.Compile(worker_script.string(), "t1.lua", "ERR_TRUNC", "", cfg), std::exception);
    EXPECT_THROW((void) client.Compile(worker_script.string(), "t2.lua", "OK_TRUNC", "", cfg), std::exception);
    EXPECT_THROW((void) client.Compile(worker_script.string(), "t3.lua", "UNEXPECTED", "", cfg), std::exception);
    EXPECT_THROW((void) client.Compile(worker_script.string(), "t4.lua", "CRASH_ALWAYS", "", cfg), std::exception);
    EXPECT_THROW((void) client.Compile((work / "nonexistent_worker").string(), "t5.lua", "x", "", cfg), std::exception);

    client.Shutdown();
    std::filesystem::remove_all(work);
}
#endif

#if !defined(_WIN32)
TEST(selfhost_client, compiler_compile_file_and_string_via_selfhost_worker) {
    auto &client = SelfhostCompilerClient::Instance();
    client.Shutdown();

    const auto work = std::filesystem::temp_directory_path() / ("fakelua_sh_compiler_test_" + std::to_string(::getpid()));
    std::filesystem::remove_all(work);
    std::filesystem::create_directories(work);
    const auto worker_script = work / "c_bc_worker.py";
    const auto lua_file = work / "sample.lua";
    {
        std::ofstream ofs(lua_file);
        ofs << "function sh_val() return 77 end\n";
    }

    const std::string py_body = R"PY(#!/usr/bin/env python3
import struct, sys

stdin = sys.stdin.buffer
stdout = sys.stdout.buffer

def make_bc(name, val):
    out = bytearray(b"FLBC0001")
    out += struct.pack("<II", 0, 1) # 0 globals, 1 proto
    nb = name.encode()
    out += struct.pack("<I", len(nb)) + nb
    out += struct.pack("<IBIB", 0, 0, 8, 0) # params, vararg, max_stack, uses_boxes
    out += struct.pack("<IBq", 1, 2, val) # 1 const: tag 2 (int) = val
    out += struct.pack("<III", 0, 0, 2) # 0 upvals, 0 children, 2 insts
    # LOADK (op=1? use RETURN only? Wait: let's look up op indices or emit LOADK/RETURN)
    # Instead, emit LOADK(a=0,b=0,c=0,sbx=0) and RETURN(a=0,b=1,c=0,sbx=0) using opcodes passed via sym? No, passed as argv!
    out += struct.pack("<BBBBii", int(sys.argv[2]), 0, 0, 0, 0, 1)
    out += struct.pack("<BBBBii", int(sys.argv[3]), 0, 1, 0, 0, 2)
    out += struct.pack("<II", 0, 1) # 0 local, 1 export
    out += struct.pack("<I", len(nb)) + nb + struct.pack("<I", 0)
    out += struct.pack("<i", -1) # no init
    return bytes(out)

while True:
    line = stdin.readline()
    if not line:
        break
    line_s = line.decode("utf-8", errors="replace").strip()
    if line_s == "QUIT":
        break
    parts = line_s.split()
    if len(parts) != 6 or parts[0] != "COMPILE":
        break
    nlen, slen, symlen = int(parts[3]), int(parts[4]), int(parts[5])
    name = stdin.read(nlen).decode("utf-8")
    src = stdin.read(slen).decode("utf-8")
    sym = stdin.read(symlen).decode("utf-8")
    c_code = (
        '#line 1 "<fakelua-generated>"\n'
        '#line 1 "' + name + '"\n'
        'typedef struct { int type_; union { long long i; double f; void *p; } data_; } CVar;\n'
        'typedef struct { const char *lua_name; const void *addr; int params_count; int is_vararg; } FlAotFunction;\n'
        'static CVar fn_sh_val(void *cl) { (void)cl; CVar r; r.type_ = 2; r.data_.i = 77; return r; }\n'
        'static CVar fn_anon(void *cl) { (void)cl; CVar r; r.type_ = 2; r.data_.i = 1; return r; }\n'
        'void *__fakelua_bind(void *a, void *b, void *c, const char *d, void *e, void *f, const void *g, void *h, int *i, const void *j) {\n'
        '  (void)a;(void)b;(void)c;(void)d;(void)e;(void)f;(void)g;(void)h;(void)i;(void)j; return (void*)0;\n'
        '}\n'
        'const FlAotFunction __fakelua_aot_manifest[] = {\n'
        '  {"sh_val", (const void *)&fn_sh_val, 0, 0},\n'
        '  {"__fl_func_0", (const void *)&fn_anon, 0, 0},\n'
        '};\n'
        'const unsigned int __fakelua_aot_manifest_count = 2;\n'
    ).encode("utf-8")
    bc = make_bc("sh_val", 77)
    stdout.write(("__FLW_OK__ " + str(len(c_code)) + " " + str(len(bc)) + "\n").encode() + c_code + bc)
    stdout.flush()
)PY";

    const auto wrapper = work / "worker_wrapper.sh";
    {
        std::ofstream ofs(worker_script);
        ofs << py_body;
    }
    {
        std::ofstream ofs(wrapper);
        ofs << "#!/bin/sh\nexec python3 " << worker_script.string() << " \"$@\" "
            << static_cast<int>(Op::LOADK) << " " << static_cast<int>(Op::RETURN) << "\n";
    }
    std::filesystem::permissions(worker_script, std::filesystem::perms::owner_all);
    std::filesystem::permissions(wrapper, std::filesystem::perms::owner_all);

    const char *prev_env = std::getenv("FAKELUA_SELFHOST_COMPILER");
    const std::string saved_env = prev_env ? prev_env : "";
    ::setenv("FAKELUA_SELFHOST_COMPILER", wrapper.string().c_str(), 1);
    struct EnvRestore {
        const char *prev;
        std::string saved;
        ~EnvRestore() {
            SelfhostCompilerClient::Instance().Shutdown();
            if (prev) ::setenv("FAKELUA_SELFHOST_COMPILER", saved.c_str(), 1);
            else ::unsetenv("FAKELUA_SELFHOST_COMPILER");
        }
    } restore{prev_env, saved_env};

    FakeluaStateGuard guard;
    State *s = guard.GetState();
    CompileConfig cfg;
    cfg.record_c_code = true;
    cfg.aot_mode = true;

    // CompileFile via selfhost (exercises TCC + GCC manifest registration + Interp bytecode + record_c_code + aot_mode)
    CompileFile(s, lua_file.string(), cfg);
    for (auto jt: AllJitTypes()) {
        int64_t r = 0;
        Call(s, jt, "sh_val", r);
        EXPECT_EQ(r, 77);
    }

    // CompileString via selfhost (exercises #line "<fakelua-string>" rewrite)
    CompileString(s, "function sh_val() return 77 end", cfg);
    EXPECT_NE(GetLastRecordedCCode(s).find("<fakelua-string>"), std::string::npos);

    // Missing file error via selfhost path
    EXPECT_THROW(CompileFile(s, (work / "does_not_exist.lua").string(), cfg), std::exception);

    client.Shutdown();
    std::filesystem::remove_all(work);
}
#endif
