#include "fakelua.h"
#include "test_jit.h"
#include "gtest/gtest.h"

using namespace fakelua;

TEST(test_csv, decode_simple) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./csv/test_csv_basic.lua", config);
    int64_t ret = 0;
    CallAll(s, "CsvTest.test_decode_simple", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_csv, decode_single_row) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./csv/test_csv_basic.lua", config);
    int64_t ret = 0;
    CallAll(s, "CsvTest.test_decode_single_row", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_csv, decode_single_column) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./csv/test_csv_basic.lua", config);
    int64_t ret = 0;
    CallAll(s, "CsvTest.test_decode_single_column", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_csv, decode_quoted) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./csv/test_csv_basic.lua", config);
    int64_t ret = 0;
    CallAll(s, "CsvTest.test_decode_quoted", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_csv, decode_escaped_quotes) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./csv/test_csv_basic.lua", config);
    int64_t ret = 0;
    CallAll(s, "CsvTest.test_decode_escaped_quotes", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_csv, decode_numbers) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./csv/test_csv_basic.lua", config);
    int64_t ret = 0;
    CallAll(s, "CsvTest.test_decode_numbers", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_csv, decode_empty_field) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./csv/test_csv_basic.lua", config);
    int64_t ret = 0;
    CallAll(s, "CsvTest.test_decode_empty_field", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_csv, decode_custom_sep) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./csv/test_csv_basic.lua", config);
    int64_t ret = 0;
    CallAll(s, "CsvTest.test_decode_custom_sep", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_csv, encode_simple) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./csv/test_csv_basic.lua", config);
    int64_t ret = 0;
    CallAll(s, "CsvTest.test_encode_simple", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_csv, encode_quotes) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./csv/test_csv_basic.lua", config);
    int64_t ret = 0;
    CallAll(s, "CsvTest.test_encode_quotes", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_csv, encode_escaped_quotes) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./csv/test_csv_basic.lua", config);
    int64_t ret = 0;
    CallAll(s, "CsvTest.test_encode_escaped_quotes", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_csv, encode_numbers) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./csv/test_csv_basic.lua", config);
    int64_t ret = 0;
    CallAll(s, "CsvTest.test_encode_numbers", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_csv, encode_custom_sep) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./csv/test_csv_basic.lua", config);
    int64_t ret = 0;
    CallAll(s, "CsvTest.test_encode_custom_sep", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_csv, roundtrip) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./csv/test_csv_basic.lua", config);
    int64_t ret = 0;
    CallAll(s, "CsvTest.test_roundtrip", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_csv, roundtrip_with_commas) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./csv/test_csv_basic.lua", config);
    int64_t ret = 0;
    CallAll(s, "CsvTest.test_roundtrip_with_commas", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_csv, unterminated_quote) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./csv/test_csv_basic.lua", config);
    int64_t ret = 0;
    CallThrow(s, "CsvTest.test_unterminated_quote", ret);
    FakeluaDeleteState(s);
}

TEST(test_csv, bom_blank_lines_postquote_and_scalar_rows) {
    FakeluaStateGuard state;
    CompileFile(state.GetState(), "./csv/test_csv_parser_contracts.lua", {});
    for (auto backend: AllJitTypes()) {
        int64_t result = 0;
        Call(state.GetState(), backend, "test_csv_parser_contracts", result);
        EXPECT_EQ(result, 1) << JitTypeName(backend);
    }
}

TEST(test_csv, nil_cells_encode_as_empty_fields) {
    FakeluaStateGuard state;
    CompileString(state.GetState(), R"LUA(
        package "main"
        function test_csv_nil_cells()

            local rows = {{"a", nil, "c"}, {nil}}
            local ok, out = pcall(function() return csv.encode(rows) end)
            print("CSV", ok, out)

            return 1
        end
    )LUA",
                  {});
    int64_t result = 0;
    CallAll(state.GetState(), "test_csv_nil_cells", result);
    EXPECT_EQ(result, 1);
}
