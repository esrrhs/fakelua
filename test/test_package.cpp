#include "compile/compiler.h"
#include "fakelua.h"
#include "gtest/gtest.h"

#include <functional>
#include <vector>

using namespace fakelua;

static void PackageRunHelper(const std::function<void(State *, JITType, bool)> &f) {
    const auto s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    for (const auto type: AllJitTypes()) {
        f(s, type, true);
        f(s, type, false);
    }
    FakeluaDeleteState(s);
}

TEST(package, test_package_basic) {
    PackageRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./package/player.lua", {.debug_mode = debug_mode});
        CompileFile(s, "./package/bag.lua", {.debug_mode = debug_mode});
        CompileFile(s, "./package/test_package.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 317);
    });
}

TEST(package, test_package_edge) {
    PackageRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./package/test_package_lib.lua", {.debug_mode = debug_mode});
        CompileFile(s, "./package/test_package_assign.lua", {.debug_mode = debug_mode});
        CompileFile(s, "./package/test_package_ping.lua", {.debug_mode = debug_mode});
        CompileFile(s, "./package/test_package_pong.lua", {.debug_mode = debug_mode});
        CompileFile(s, "./package/test_package_edge.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test_package_edge", ret);
        ASSERT_EQ(ret, 5000);
    });
}

TEST(package, three_declaration_forms_cross_call) {
    FakeluaStateGuard sg;
    auto *s = sg.GetState();
    SetDebugLogLevel(s, LogLevel::Off);
    CompileConfig cfg;
    cfg.debug_mode = false;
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
function use_packages()
    if Left.add(2, 3) ~= 5 then return 1 end
    if Right.add(5, 1) ~= 4 then return 2 end
    if Mid.add(3, 4) ~= 12 then return 3 end
    return 0
end
)", cfg));
    for (const auto jit: AllJitTypes()) {
        int ret = -1;
        Call(s, jit, "use_packages", ret);
        EXPECT_EQ(ret, 0) << static_cast<int>(jit);
    }
}

TEST(package, missing_declaration_still_compiles) {
    FakeluaStateGuard sg;
    auto *s = sg.GetState();
    SetDebugLogLevel(s, LogLevel::Off);
    CompileConfig cfg;
    cfg.debug_mode = false;
    ASSERT_NO_THROW(CompileString(s, "function bare() return 1 end\n", cfg));
    for (const auto jit: AllJitTypes()) {
        int ret = 0;
        Call(s, jit, "bare", ret);
        EXPECT_EQ(ret, 1) << static_cast<int>(jit);
    }
}

TEST(package, declaration_must_be_first) {
    FakeluaStateGuard sg;
    auto *s = sg.GetState();
    SetDebugLogLevel(s, LogLevel::Off);
    try {
        CompileString(s, "local x = 1\npackage \"Late\"\nfunction f() return x end\n", {.debug_mode = false});
        FAIL() << "a package declaration after another statement should fail";
    } catch (const std::exception &e) {
        EXPECT_NE(std::string(e.what()).find("unsupported file-level statement"), std::string::npos) << e.what();
    }
}
