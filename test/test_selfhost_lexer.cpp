// Stage 1 自举差分测试：纯 Lua 词法分析器（selfhost/lexer.lua）对 test/lua
// 全语料的 token 流必须与 C++ flex 版本（MyFlexer）逐 token 一致
//（种类、文本值、起止行列）。词法错误的文件比对错误关键短语。
#include "compile/bison/parser.h"
#include "compile/my_flexer.h"
#include "fakelua.h"
#include "gtest/gtest.h"

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {

using namespace fakelua;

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
