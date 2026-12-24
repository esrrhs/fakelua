#include <gtest/gtest.h>

#include "fakelua.h"
#include "test_jit.h"

using namespace fakelua;

TEST(test_utf8, test_utf8_char) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./utf8/test_utf8_char.lua", config);
        double res = 0;
        Call(s, jit_type, "test_utf8_char", res);
        EXPECT_NEAR(res, 6000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_utf8, test_utf8_codepoint) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./utf8/test_utf8_codepoint.lua", config);
        double res = 0;
        Call(s, jit_type, "test_utf8_codepoint", res);
        EXPECT_NEAR(res, 6000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_utf8, test_utf8_len) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./utf8/test_utf8_len.lua", config);
        double res = 0;
        Call(s, jit_type, "test_utf8_len", res);
        EXPECT_NEAR(res, 6000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_utf8, test_utf8_offset) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./utf8/test_utf8_offset.lua", config);
        double res = 0;
        Call(s, jit_type, "test_utf8_offset", res);
        EXPECT_NEAR(res, 6000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_utf8, test_utf8_charpattern) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./utf8/test_utf8_charpattern.lua", config);
        double res = 0;
        Call(s, jit_type, "test_utf8_charpattern", res);
        EXPECT_NEAR(res, 6000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_utf8, test_utf8_codes) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./utf8/test_utf8_codes.lua", config);
        double res = 0;
        Call(s, jit_type, "test_utf8_codes", res);
        EXPECT_NEAR(res, 6000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_utf8, test_utf8_char_boundary) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./utf8/test_utf8_char_boundary.lua", config);
        double res = 0;
        Call(s, jit_type, "test_utf8_char_boundary", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_utf8, test_utf8_codepoint_boundary) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./utf8/test_utf8_codepoint_boundary.lua", config);
        double res = 0;
        Call(s, jit_type, "test_utf8_codepoint_boundary", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_utf8, test_utf8_len_boundary) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./utf8/test_utf8_len_boundary.lua", config);
        double res = 0;
        Call(s, jit_type, "test_utf8_len_boundary", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_utf8, test_utf8_offset_boundary) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./utf8/test_utf8_offset_boundary.lua", config);
        double res = 0;
        Call(s, jit_type, "test_utf8_offset_boundary", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_utf8, test_utf8_codes_boundary) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./utf8/test_utf8_codes_boundary.lua", config);
        double res = 0;
        Call(s, jit_type, "test_utf8_codes_boundary", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_utf8, test_utf8_boundary_error) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    CompileFile(s, "./utf8/test_utf8_boundary_error.lua", config);

    // TCC 是 C 编译器，不支持 C++ 异常传播，只测试 GCC 后端
    double res = 0;
    CallThrow(s, "test_utf8_char_bad_arg", res);
    CallThrow(s, "test_utf8_codepoint_bad_arg", res);
    CallThrow(s, "test_utf8_len_bad_arg", res);
    CallThrow(s, "test_utf8_offset_bad_arg", res);

    FakeluaDeleteState(s);
}

TEST(test_utf8, test_utf8_optnil) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./utf8/test_utf8_optnil.lua", config);
        double res = 0;
        Call(s, jit_type, "test_utf8_optnil", res);
        EXPECT_NEAR(res, 691, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_utf8, test_utf8_bounds) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./utf8/test_utf8_bounds.lua", config);
        int64_t res = 0;
        Call(s, jit_type, "test_utf8_bounds", res);
        EXPECT_EQ(res, 5000LL);
    }

    FakeluaDeleteState(s);
}

TEST(test_utf8, rejects_overlong_surrogate_out_of_range_and_truncated_sequences) {
    FakeluaStateGuard state;
    CompileFile(state.GetState(), "./utf8/test_utf8_invalid_sequences.lua", {});
    for (auto backend: AllJitTypes()) {
        SCOPED_TRACE(JitTypeName(backend));
        int64_t result = 0;
        Call(state.GetState(), backend, "test_utf8_invalid_sequences", result);
        EXPECT_EQ(result, 1);
    }
}

TEST(test_utf8, lax_mode_for_len_codepoint_and_codes) {
    FakeluaStateGuard state;
    SetDebugLogLevel(state.GetState(), LogLevel::Off);
    ASSERT_NO_THROW(CompileString(state.GetState(), ReadLuaSource("./utf8/test_utf8_lax_mode_len_codepoint_codes.lua"), {.debug_mode = false}));
    for (auto backend: AllJitTypes()) {
        SCOPED_TRACE(JitTypeName(backend));
        int64_t result = -1;
        Call(state.GetState(), backend, "test_utf8_lax", result);
        EXPECT_EQ(result, 0);
    }
}
