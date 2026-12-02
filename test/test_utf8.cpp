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
    ASSERT_NO_THROW(CompileString(state.GetState(), R"(
function test_utf8_lax()
    local sur = "\237\160\128" -- U+D800
    local len_strict, pos_strict = utf8.len(sur)
    if len_strict ~= nil or pos_strict ~= 1 then return 1 end
    local len_false, pos_false = utf8.len(sur, 1, -1, false)
    if len_false ~= nil or pos_false ~= 1 then return 2 end
    local len_nil, pos_nil = utf8.len(sur, 1, -1, nil)
    if len_nil ~= nil or pos_nil ~= 1 then return 3 end
    if utf8.len(sur, 1, -1, true) ~= 1 then return 4 end
    if utf8.len(sur, 1, -1, 1) ~= 1 then return 5 end
    if utf8.codepoint(sur, 1, -1, true) ~= 0xD800 then return 6 end
    if pcall(function() return utf8.codepoint(sur, 1, -1, false) end) then return 7 end

    -- Extended 4/5/6-byte UTF-8 up to 0x7FFFFFFF in lax mode
    local ext4 = "\244\144\128\128" -- 0x110000
    local ext5 = "\248\136\128\128\128" -- 0x200000
    local ext6a = "\252\132\128\128\128\128" -- 0x4000000
    local ext6b = "\253\191\191\191\191\191" -- 0x7FFFFFFF
    if utf8.len(ext4) ~= nil or utf8.len(ext4, 1, -1, true) ~= 1 then return 8 end
    if utf8.codepoint(ext4, 1, -1, true) ~= 0x110000 then return 9 end
    if utf8.len(ext5) ~= nil or utf8.len(ext5, 1, -1, true) ~= 1 then return 10 end
    if utf8.codepoint(ext5, 1, -1, true) ~= 0x200000 then return 11 end
    if utf8.len(ext6a) ~= nil or utf8.len(ext6a, 1, -1, true) ~= 1 then return 12 end
    if utf8.codepoint(ext6a, 1, -1, true) ~= 0x4000000 then return 13 end
    if utf8.len(ext6b) ~= nil or utf8.len(ext6b, 1, -1, true) ~= 1 then return 14 end
    if utf8.codepoint(ext6b, 1, -1, true) ~= 0x7FFFFFFF then return 15 end

    -- Overlong encodings and 0xFE/0xFF stay invalid even in lax mode
    local overlongs = {
        "\192\128",
        "\224\128\128",
        "\240\128\128\128",
        "\248\128\128\128\128",
        "\252\128\128\128\128\128",
        "\254\128\128\128\128\128",
        "\255",
    }
    for i = 1, #overlongs do
        local l, p = utf8.len(overlongs[i], 1, -1, true)
        if l ~= nil or p ~= 1 then return 20 + i end
        if pcall(function() return utf8.codepoint(overlongs[i], 1, -1, true) end) then return 30 + i end
    end

    -- utf8.codes with lax=true vs strict
    local mixed = "A" .. sur .. ext6b
    local positions = {}
    local cps = {}
    for p, c in utf8.codes(mixed, true) do
        positions[#positions + 1] = p
        cps[#cps + 1] = c
    end
    if #positions ~= 3 then return 40 end
    if positions[1] ~= 1 or cps[1] ~= 0x41 then return 41 end
    if positions[2] ~= 2 or cps[2] ~= 0xD800 then return 42 end
    if positions[3] ~= 5 or cps[3] ~= 0x7FFFFFFF then return 43 end
    if pcall(function()
        for p, c in utf8.codes(mixed) do end
    end) then return 44 end

    return 0
end
)", {.debug_mode = false}));
    for (auto backend: AllJitTypes()) {
        SCOPED_TRACE(JitTypeName(backend));
        int64_t result = -1;
        Call(state.GetState(), backend, "test_utf8_lax", result);
        EXPECT_EQ(result, 0);
    }
}
