#include "fakelua.h"
#include "test_jit.h"
#include "gtest/gtest.h"

using namespace fakelua;

TEST(test_toml, decode_int) {
    for (auto jit_type: AllJitTypes()) {
        State *s = FakeluaNewState();
        ASSERT_NE(s, nullptr);
        CompileConfig config;
        CompileFile(s, "./toml/test_toml_basic.lua", config);
        int64_t ret = 0;
        Call(s, jit_type, "TomlTest.test_decode_int", ret);
        EXPECT_EQ(ret, 1);
        FakeluaDeleteState(s);
    }
}

TEST(test_toml, decode_float) {
    for (auto jit_type: AllJitTypes()) {
        State *s = FakeluaNewState();
        ASSERT_NE(s, nullptr);
        CompileConfig config;
        CompileFile(s, "./toml/test_toml_basic.lua", config);
        int64_t ret = 0;
        Call(s, jit_type, "TomlTest.test_decode_float", ret);
        EXPECT_EQ(ret, 1);
        FakeluaDeleteState(s);
    }
}

TEST(test_toml, decode_bool) {
    for (auto jit_type: AllJitTypes()) {
        State *s = FakeluaNewState();
        ASSERT_NE(s, nullptr);
        CompileConfig config;
        CompileFile(s, "./toml/test_toml_basic.lua", config);
        int64_t ret = 0;
        Call(s, jit_type, "TomlTest.test_decode_bool", ret);
        EXPECT_EQ(ret, 1);
        FakeluaDeleteState(s);
    }
}

TEST(test_toml, decode_string) {
    for (auto jit_type: AllJitTypes()) {
        State *s = FakeluaNewState();
        ASSERT_NE(s, nullptr);
        CompileConfig config;
        CompileFile(s, "./toml/test_toml_basic.lua", config);
        int64_t ret = 0;
        Call(s, jit_type, "TomlTest.test_decode_string", ret);
        EXPECT_EQ(ret, 1);
        FakeluaDeleteState(s);
    }
}

TEST(test_toml, decode_array) {
    for (auto jit_type: AllJitTypes()) {
        State *s = FakeluaNewState();
        ASSERT_NE(s, nullptr);
        CompileConfig config;
        CompileFile(s, "./toml/test_toml_basic.lua", config);
        int64_t ret = 0;
        Call(s, jit_type, "TomlTest.test_decode_array", ret);
        EXPECT_EQ(ret, 1);
        FakeluaDeleteState(s);
    }
}

TEST(test_toml, decode_table) {
    for (auto jit_type: AllJitTypes()) {
        State *s = FakeluaNewState();
        ASSERT_NE(s, nullptr);
        CompileConfig config;
        CompileFile(s, "./toml/test_toml_basic.lua", config);
        int64_t ret = 0;
        Call(s, jit_type, "TomlTest.test_decode_table", ret);
        EXPECT_EQ(ret, 1);
        FakeluaDeleteState(s);
    }
}

TEST(test_toml, decode_error) {
    for (auto jit_type: AllJitTypes()) {
        State *s = FakeluaNewState();
        ASSERT_NE(s, nullptr);
        CompileConfig config;
        CompileFile(s, "./toml/test_toml_basic.lua", config);
        int64_t ret = 0;
        Call(s, jit_type, "TomlTest.test_decode_error", ret);
        EXPECT_EQ(ret, 1);
        FakeluaDeleteState(s);
    }
}

TEST(test_toml, encode_basic) {
    for (auto jit_type: AllJitTypes()) {
        State *s = FakeluaNewState();
        ASSERT_NE(s, nullptr);
        CompileConfig config;
        CompileFile(s, "./toml/test_toml_basic.lua", config);
        int64_t ret = 0;
        Call(s, jit_type, "TomlTest.test_encode_basic", ret);
        EXPECT_EQ(ret, 1);
        FakeluaDeleteState(s);
    }
}

TEST(test_toml, roundtrip) {
    for (auto jit_type: AllJitTypes()) {
        State *s = FakeluaNewState();
        ASSERT_NE(s, nullptr);
        CompileConfig config;
        CompileFile(s, "./toml/test_toml_basic.lua", config);
        int64_t ret = 0;
        Call(s, jit_type, "TomlTest.test_roundtrip", ret);
        EXPECT_EQ(ret, 1);
        FakeluaDeleteState(s);
    }
}

TEST(test_toml, decode_date) {
    for (auto jit_type: AllJitTypes()) {
        State *s = FakeluaNewState();
        ASSERT_NE(s, nullptr);
        CompileConfig config;
        CompileFile(s, "./toml/test_toml_basic.lua", config);
        int64_t ret = 0;
        Call(s, jit_type, "TomlTest.test_decode_date", ret);
        EXPECT_EQ(ret, 1);
        FakeluaDeleteState(s);
    }
}

TEST(test_toml, decode_time) {
    for (auto jit_type: AllJitTypes()) {
        State *s = FakeluaNewState();
        ASSERT_NE(s, nullptr);
        CompileConfig config;
        CompileFile(s, "./toml/test_toml_basic.lua", config);
        int64_t ret = 0;
        Call(s, jit_type, "TomlTest.test_decode_time", ret);
        EXPECT_EQ(ret, 1);
        FakeluaDeleteState(s);
    }
}

TEST(test_toml, decode_datetime) {
    for (auto jit_type: AllJitTypes()) {
        State *s = FakeluaNewState();
        ASSERT_NE(s, nullptr);
        CompileConfig config;
        CompileFile(s, "./toml/test_toml_basic.lua", config);
        int64_t ret = 0;
        Call(s, jit_type, "TomlTest.test_decode_datetime", ret);
        EXPECT_EQ(ret, 1);
        FakeluaDeleteState(s);
    }
}

TEST(test_toml, encode_nested_table) {
    for (auto jit_type: AllJitTypes()) {
        State *s = FakeluaNewState();
        ASSERT_NE(s, nullptr);
        CompileConfig config;
        CompileFile(s, "./toml/test_toml_basic.lua", config);
        int64_t ret = 0;
        Call(s, jit_type, "TomlTest.test_encode_nested_table", ret);
        EXPECT_EQ(ret, 1);
        FakeluaDeleteState(s);
    }
}

TEST(test_toml, encode_bool_float) {
    for (auto jit_type: AllJitTypes()) {
        State *s = FakeluaNewState();
        ASSERT_NE(s, nullptr);
        CompileConfig config;
        CompileFile(s, "./toml/test_toml_basic.lua", config);
        int64_t ret = 0;
        Call(s, jit_type, "TomlTest.test_encode_bool_float", ret);
        EXPECT_EQ(ret, 1);
        FakeluaDeleteState(s);
    }
}

TEST(test_toml, encode_array_with_tables) {
    for (auto jit_type: AllJitTypes()) {
        State *s = FakeluaNewState();
        ASSERT_NE(s, nullptr);
        CompileConfig config;
        CompileFile(s, "./toml/test_toml_basic.lua", config);
        int64_t ret = 0;
        Call(s, jit_type, "TomlTest.test_encode_array_with_tables", ret);
        EXPECT_EQ(ret, 1);
        FakeluaDeleteState(s);
    }
}

TEST(test_toml, encode_top_scalar) {
    for (auto jit_type: AllJitTypes()) {
        State *s = FakeluaNewState();
        ASSERT_NE(s, nullptr);
        CompileConfig config;
        CompileFile(s, "./toml/test_toml_basic.lua", config);
        int64_t ret = 0;
        Call(s, jit_type, "TomlTest.test_encode_top_scalar", ret);
        EXPECT_EQ(ret, 1);
        FakeluaDeleteState(s);
    }
}

TEST(test_toml, encode_empty_table) {
    for (auto jit_type: AllJitTypes()) {
        State *s = FakeluaNewState();
        ASSERT_NE(s, nullptr);
        CompileConfig config;
        CompileFile(s, "./toml/test_toml_basic.lua", config);
        int64_t ret = 0;
        Call(s, jit_type, "TomlTest.test_encode_empty_table", ret);
        EXPECT_EQ(ret, 1);
        FakeluaDeleteState(s);
    }
}

TEST(test_toml, encode_cyclic) {
    for (auto jit_type: AllJitTypes()) {
        State *s = FakeluaNewState();
        ASSERT_NE(s, nullptr);
        CompileConfig config;
        CompileFile(s, "./toml/test_toml_basic.lua", config);
        int64_t ret = 0;
        Call(s, jit_type, "TomlTest.test_encode_cyclic", ret);
        EXPECT_EQ(ret, 1);
        FakeluaDeleteState(s);
    }
}

TEST(test_toml, unsupported_fields_are_skipped_and_nested_depth_is_bounded) {
    FakeluaStateGuard state;
    CompileConfig config;
    CompileFile(state.GetState(), "./toml/test_toml_additional_contracts.lua", config);
    int64_t result = 0;
    CallAll(state.GetState(), "test_toml_contracts", result);
    EXPECT_EQ(result, 1);
}

TEST(test_toml, decode_multiline_strings_escapes_and_comments) {
    FakeluaStateGuard guard;
    State *s = guard.GetState();
    CompileString(s, R"LUA(
package "TomlEdge"
function test_multiline_and_escapes()
    local src = "# header comment\n"
        .. "s1 = \"hello \\\"world\\\"\"\n"
        .. "s2 = '''line1\nline2'''\n"
        .. "s3 = \"\"\"multi\n\\\"quoted\\\"\"\"\"\n"
        .. "s4 = 'literal'\n"
        .. "arr = [1, 2, 3]\n"
    local t = toml.decode(src)
    if t.s1 ~= 'hello "world"' then return -1 end
    if t.s2 ~= "line1\nline2" then return -2 end
    if t.s4 ~= "literal" then return -3 end
    if #t.arr ~= 3 then return -4 end
    return 1
end
)LUA",
                  {});
    int64_t r = 0;
    CallAll(s, "TomlEdge.test_multiline_and_escapes", r);
    EXPECT_EQ(r, 1);
}

TEST(test_toml, deeply_nested_arrays_and_inline_tables_are_rejected_on_decode) {
    FakeluaStateGuard state;
    CompileString(state.GetState(), R"LUA(
        package "main"
        function test_toml_decode_nesting()
            local arr = "a = " .. string.rep("[", 70) .. string.rep("]", 70)
            local ok, err = pcall(function() return toml.decode(arr) end)
            if ok or string.find(tostring(err), "nesting too deep", 1, true) == nil then return -1 end
            local tbl = "a = " .. string.rep("{k = ", 70) .. "1" .. string.rep("}", 70)
            ok, err = pcall(function() return toml.decode(tbl) end)
            if ok or string.find(tostring(err), "nesting too deep", 1, true) == nil then return -2 end
            return 1
        end
    )LUA",
                  {});
    int64_t result = 0;
    CallAll(state.GetState(), "test_toml_decode_nesting", result);
    EXPECT_EQ(result, 1);
}
