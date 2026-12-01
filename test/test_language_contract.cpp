#include "fakelua.h"
#include "gtest/gtest.h"

#include <string>

using namespace fakelua;

namespace {

CompileConfig QuietConfig() {
    CompileConfig cfg;
    cfg.debug_mode = false;
    return cfg;
}

CompileConfig KernelConfig() {
    CompileConfig cfg = QuietConfig();
    cfg.mode = CompileMode::Kernel;
    return cfg;
}

FakeluaStateGuard QuietState() {
    FakeluaStateGuard sg;
    SetDebugLogLevel(sg.GetState(), LogLevel::Off);
    return sg;
}

void ExpectCompileFails(const std::string &src, const std::string &needle, const CompileConfig &cfg = QuietConfig()) {
    auto sg = QuietState();
    try {
        CompileString(sg.GetState(), src, cfg);
        FAIL() << "expected compile failure containing \"" << needle << "\"\n" << src;
    } catch (const std::exception &e) {
        EXPECT_NE(std::string(e.what()).find(needle), std::string::npos) << e.what();
    }
}

void ExpectRuns(const std::string &src, const char *fn, int expected, const CompileConfig &cfg = QuietConfig()) {
    auto sg = QuietState();
    ASSERT_NO_THROW(CompileString(sg.GetState(), src, cfg)) << src;
    for (const auto jit: AllJitTypes()) {
        int ret = -1;
        Call(sg.GetState(), jit, fn, ret);
        EXPECT_EQ(ret, expected) << static_cast<int>(jit);
    }
}

}// namespace

TEST(language_contract, package_forms_and_cross_package_call) {
    auto sg = QuietState();
    auto *s = sg.GetState();
    const auto cfg = QuietConfig();
    ASSERT_NO_THROW(CompileString(s, R"(
package "Left"
function add(a, b)
    return a + b
end
)", cfg));
    ASSERT_NO_THROW(CompileString(s, R"(
package = "Right"
function add(a, b)
    return a - b
end
)", cfg));
    ASSERT_NO_THROW(CompileString(s, R"(
package("Mid")
function add(a, b)
    return a * b
end
)", cfg));
    ASSERT_NO_THROW(CompileString(s, R"(
function use()
    if Left.add(2, 3) ~= 5 then return 1 end
    if Right.add(5, 1) ~= 4 then return 2 end
    if Mid.add(3, 4) ~= 12 then return 3 end
    return 0
end
)", cfg));
    for (const auto jit: AllJitTypes()) {
        int ret = -1;
        Call(s, jit, "use", ret);
        EXPECT_EQ(ret, 0) << static_cast<int>(jit);
    }
}

TEST(language_contract, missing_package_still_compiles) {
    ExpectRuns(R"(
function bare()
    return 1
end
)", "bare", 1);
}

TEST(language_contract, package_must_be_first_when_present) {
    ExpectCompileFails(R"(
local x = 1
package "Late"
function f()
    return x
end
)", "unsupported file-level statement");
}

TEST(language_contract, file_level_executable_statements_fail) {
    ExpectCompileFails("function f() return 1 end\nf()\n", "unsupported file-level statement");
    ExpectCompileFails("a = 1\n", "unsupported file-level statement");
    ExpectCompileFails("return 1\n", "unsupported file-level statement");
    ExpectCompileFails("if true then end\n", "unsupported file-level statement");
    ExpectCompileFails("while false do end\n", "unsupported file-level statement");
}

TEST(language_contract, file_level_local_cannot_be_reassigned) {
    ExpectCompileFails(R"(
local a = 1
function f()
    a = 2
    return a
end
)", "cannot reassign file-level constant");
}

TEST(language_contract, no_implicit_globals) {
    ExpectCompileFails(R"(
function main()
    x = 1
    return x
end
)", "no implicit globals");
    ExpectCompileFails(R"(
function main()
    return x
end
)", "no implicit globals");
}

TEST(language_contract, direct_call_arity_is_compile_time) {
    const char *header = R"(
local function g(a, b)
    return a
end
local function h(...)
    return 7
end
)";
    ExpectCompileFails(std::string(header) + "function few() return g(1) end\n", "wrong number of arguments");
    ExpectCompileFails(std::string(header) + "function many() return g(1, 2, 3) end\n", "wrong number of arguments");
    ExpectRuns(std::string(header) + "function ok() return h(1, 2, 3) end\n", "ok", 7);
}

TEST(language_contract, named_call_arity_is_runtime) {
    auto sg = QuietState();
    auto *s = sg.GetState();
    const auto cfg = QuietConfig();
    ASSERT_NO_THROW(CompileString(s, R"(
package "Lib"
function g(a, b)
    return a
end
)", cfg));
    ASSERT_NO_THROW(CompileString(s, R"(
function call_few()
    return Lib.g(1)
end
function call_many()
    return Lib.g(1, 2, 3)
end
function call_ok()
    return Lib.g(4, 5)
end
)", cfg));
    for (const auto jit: AllJitTypes()) {
        int ret = 0;
        EXPECT_THROW(Call(s, jit, "call_few", ret), std::exception);
        EXPECT_THROW(Call(s, jit, "call_many", ret), std::exception);
        ret = 0;
        Call(s, jit, "call_ok", ret);
        EXPECT_EQ(ret, 4);
    }
}

TEST(language_contract, no_implicit_numeric_conversion) {
    const char *src = R"(
function bad()
    return "10" + 1
end
)";
    auto sg = QuietState();
    ASSERT_NO_THROW(CompileString(sg.GetState(), src, QuietConfig()));
    for (const auto jit: AllJitTypes()) {
        int ret = 0;
        try {
            Call(sg.GetState(), jit, "bad", ret);
            FAIL() << "\"10\" + 1 must not become 11";
        } catch (const std::exception &e) {
            EXPECT_NE(std::string(e.what()).find("non-numeric"), std::string::npos) << e.what();
            EXPECT_EQ(ret, 0);
        }
    }
}

TEST(language_contract, colon_call_inserts_receiver) {
    ExpectRuns(R"(
function colon_ok()
    local T = {}
    T.f = function(self, x)
        return x
    end
    if T:f(1) ~= 1 then return 1 end
    if T.f(T, 1) ~= 1 then return 2 end
    return 0
end
)", "colon_ok", 0);
    ExpectCompileFails("function T:f(x)\n    return x\nend\n", "Unsupported function name with method definition");
    ExpectCompileFails(R"(
local function f(self, x)
    return x
end
function missing()
    return f()
end
)", "wrong number of arguments");
}

TEST(language_contract, truth_and_precedence) {
    ExpectRuns(R"(
function truth()
    if not 0 then return 1 end
    if not (not false) then return 2 end
    if nil then return 3 end
    if false then return 4 end
    return 0
end
)", "truth", 0);
    ExpectRuns(R"(
function prec()
    local a, b, c, d = 2, 5, 9, 4
    if a + b % 7 ~= 7 then return 1 end
    if a * b + c // d ~= 12 then return 2 end
    if 2 ^ 3 ^ 2 ~= 512 then return 3 end
    if ("a" .. "b" .. "c") ~= "abc" then return 4 end
    if (1 | 2 & 1) ~= 1 then return 5 end
    return 0
end
)", "prec", 0);
}

TEST(language_contract, string_escapes_are_lua_not_c) {
    ExpectRuns(R"(
function escapes()
    if string.byte("\033") ~= 33 then return 1 end
    if string.byte("\027") ~= 27 then return 2 end
    if string.byte("\x1b") ~= 27 then return 3 end
    if string.byte("\x1B") ~= 27 then return 4 end
    return 0
end
)", "escapes", 0);
    ExpectCompileFails("function f() return \"\\x\" end\n", "invalid hexadecimal escape");
    ExpectCompileFails("function f() return \"\\x1\" end\n", "invalid hexadecimal escape");
    ExpectCompileFails("function f() return \"\\xzz\" end\n", "invalid hexadecimal escape");
    ExpectCompileFails("function f() return \"\\256\" end\n", "decimal escape too large");
}

TEST(language_contract, kernel_mode_rejects_float_literal_and_division) {
    const auto kernel = KernelConfig();
    ExpectCompileFails("function f() return 3.14 end\n", "floating-point literal is forbidden in --mode=kernel", kernel);
    ExpectCompileFails("function f() return 1.0 end\n", "floating-point literal is forbidden in --mode=kernel", kernel);
    ExpectCompileFails("function f() return 1e2 end\n", "floating-point literal is forbidden in --mode=kernel", kernel);
    ExpectCompileFails("function f() return -1.5 end\n", "floating-point literal is forbidden in --mode=kernel", kernel);
    ExpectCompileFails("function f() return 1 / 2 end\n", "float division '/' is forbidden in --mode=kernel", kernel);
    ExpectCompileFails(R"(
function f(a, b)
    return a / b
end
)", "float division '/' is forbidden in --mode=kernel", kernel);
    ExpectRuns(R"(
function half()
    local x = 1 / 2
    local y = 3.14
    if x == 0.5 and y > 3 then return 1 end
    return 0
end
)", "half", 1);
    ExpectRuns(R"(
function k()
    local n = 1 + 2 * 3
    local q = 7 // 2
    local s = "3.14"
    if #s ~= 4 then return 0 end
    if 0x10 ~= 16 then return 0 end
    return n + q
end
)", "k", 10, kernel);
}

TEST(language_contract, kernel_mode_allows_slash_inside_a_string) {
    ExpectRuns(R"(
function slash_text()
    local s = "1 / 2"
    if s ~= "1 / 2" then return 0 end
    return 1
end
)", "slash_text", 1, KernelConfig());
}
