#include <gtest/gtest.h>

#include "fakelua.h"
#include "native/native_common.h"
#include "native/string/lua_pattern.h"
#include "test_jit.h"

using namespace fakelua;

TEST(test_string, test_string_len) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./string/test_string_len.lua", config);
        int64_t res = 0;
        Call(s, jit_type, "test_string_len", res);
        EXPECT_EQ(res, 100);
    }

    FakeluaDeleteState(s);
}

TEST(test_string, test_string_sub) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./string/test_string_sub.lua", config);
        int64_t res = 0;
        Call(s, jit_type, "test_string_sub", res);
        EXPECT_EQ(res, 200);
    }

    FakeluaDeleteState(s);
}

TEST(test_string, test_string_rep) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./string/test_string_rep.lua", config);
        int64_t res = 0;
        Call(s, jit_type, "test_string_rep", res);
        EXPECT_EQ(res, 300);
    }

    FakeluaDeleteState(s);
}

TEST(test_string, test_string_case) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./string/test_string_case.lua", config);
        int64_t res = 0;
        Call(s, jit_type, "test_string_case", res);
        EXPECT_EQ(res, 400);
    }

    FakeluaDeleteState(s);
}

TEST(test_string, test_string_byte_char) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./string/test_string_byte_char.lua", config);
        int64_t res = 0;
        Call(s, jit_type, "test_string_byte_char", res);
        EXPECT_EQ(res, 500);
    }

    FakeluaDeleteState(s);
}

TEST(test_string, test_string_format) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./string/test_string_format.lua", config);
        int64_t res = 0;
        Call(s, jit_type, "test_string_format", res);
        EXPECT_EQ(res, 600);
    }

    FakeluaDeleteState(s);
}

TEST(test_string, test_string_dump) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./string/test_string_dump.lua", config);
        int64_t res = 0;
        Call(s, jit_type, "test_string_dump", res);
        EXPECT_EQ(res, 700);
    }

    FakeluaDeleteState(s);
}

// P1-5b：find/match/gmatch/gsub 使用 Lua 5.4 模式而非 ECMAScript 正则。
TEST(test_string, test_string_lua_pattern) {
    // 用例内含 pcall 捕获 native 异常；异常后各引擎用独立 state，避免跨引擎状态污染。
    for (auto jit_type: AllJitTypes()) {
        SCOPED_TRACE(::testing::Message() << "lua-pattern jit=" << JitTypeName(jit_type));
        State *s = FakeluaNewState();
        ASSERT_NE(s, nullptr);
        CompileConfig config;
        // 用例用 pcall 捕获 native 抛错；debug 模式下 C++ 异常穿过调试调用帧不被
        // Lua pcall 捕获（既有引擎限制），release 模式三后端行为一致。
        config.debug_mode = false;
        CompileFile(s, "./string/test_string_lua_pattern.lua", config);
        int64_t res = -1;
        Call(s, jit_type, "test", res);
        EXPECT_EQ(res, 0);
        FakeluaDeleteState(s);
    }
}

TEST(test_string, test_string_lua_pattern_cpp_regressions) {
    using namespace fakelua::string::lua_pattern;
    // 1. 100k-char match does not overflow C stack
    {
        std::string big_a(100000, 'a');
        MatchResult res;
        EXPECT_TRUE(MatchAt(big_a.data(), big_a.size(), "a*", 2, 0, res));
        EXPECT_EQ(res.end - res.begin, 100000);

        EXPECT_TRUE(MatchAt(big_a.data(), big_a.size(), "a+", 2, 0, res));
        EXPECT_EQ(res.end - res.begin, 100000);

        std::string big_ab = big_a + "b";
        EXPECT_TRUE(MatchAt(big_ab.data(), big_ab.size(), "(a*)b", 5, 0, res));
        EXPECT_EQ(res.level, 1);
        EXPECT_EQ(res.caps[0].len, 100000);
    }

    // 2. %b supports equal delimiters
    {
        std::string s1 = "\"hello\"";
        MatchResult res;
        EXPECT_TRUE(MatchAt(s1.data(), s1.size(), "%b\"\"", 4, 0, res));
        EXPECT_EQ(std::string(res.begin, res.end), "\"hello\"");

        std::string s2 = "axxxa";
        EXPECT_TRUE(MatchAt(s2.data(), s2.size(), "%baa", 4, 0, res));
        EXPECT_EQ(std::string(res.begin, res.end), "axxxa");
    }

    // 3. %b 300-char balance without bogus 200 cap
    {
        std::string inner(300, 'z');
        std::string s = "(" + inner + ")";
        MatchResult res;
        EXPECT_TRUE(MatchAt(s.data(), s.size(), "%b()", 4, 0, res));
        EXPECT_EQ(std::string(res.begin, res.end), s);
    }

    // 4. %f sees implicit NUL at end of source
    {
        std::string s = "abc";
        MatchResult res;
        EXPECT_TRUE(Search(s.data(), s.size(), "%f[^%a]", 7, 0, res));
        EXPECT_EQ(res.begin - s.data(), 3);

        std::string s2 = "hello";
        EXPECT_TRUE(Search(s2.data(), s2.size(), "%f[%A]$", 7, 0, res));
        EXPECT_EQ(res.begin - s2.data(), 5);
    }

    // 5. Quantifiers after %b and %f are treated as literals
    {
        std::string s1 = "()+";
        MatchResult res;
        EXPECT_TRUE(MatchAt(s1.data(), s1.size(), "%b()+", 5, 0, res));
        EXPECT_EQ(std::string(res.begin, res.end), "()+");

        std::string s2 = " *";
        EXPECT_TRUE(Search(s2.data(), s2.size(), "%f[*]*", 6, 0, res));
        EXPECT_EQ(std::string(res.begin, res.end), "*");
    }

    // 6. 无字面量前缀的必选字符类/集合：Search 用首字节位图快扫，结果与逐位 MatchAt 一致
    {
        std::string s = "xx12yy34";
        MatchResult res;
        EXPECT_TRUE(Search(s.data(), s.size(), "[0-9]+", 6, 0, res));
        EXPECT_EQ(std::string(res.begin, res.end), "12");
        EXPECT_TRUE(Search(s.data(), s.size(), "%d+", 3, 0, res));
        EXPECT_EQ(std::string(res.begin, res.end), "12");
        EXPECT_TRUE(Search(s.data(), s.size(), "%d+", 3, 4, res));
        EXPECT_EQ(std::string(res.begin, res.end), "34");
        EXPECT_TRUE(Search(s.data(), s.size(), "(%d+)", 5, 0, res));
        EXPECT_EQ(std::string(res.begin, res.end), "12");
        EXPECT_EQ(res.level, 1);
        EXPECT_EQ(std::string(res.caps[0].init, res.caps[0].init + res.caps[0].len), "12");
        EXPECT_FALSE(Search(s.data(), s.size(), "%d+", 3, 8, res));
    }

    // 7. gmatch：前导 '^' 不是锚点，Search(..., leading_caret_is_anchor=false) 按字面量匹配
    {
        std::string s = "x^ab";
        MatchResult res;
        EXPECT_FALSE(Search(s.data(), s.size(), "^a", 2, 0, res, true));
        EXPECT_TRUE(Search(s.data(), s.size(), "^a", 2, 0, res, false));
        EXPECT_EQ(std::string(res.begin, res.end), "^a");
    }
}

TEST(test_string, test_string_find) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./string/test_string_find.lua", config);
        int64_t res = 0;
        Call(s, jit_type, "test_string_find", res);
        EXPECT_EQ(res, 1000);
    }

    FakeluaDeleteState(s);
}

TEST(test_string, test_string_match) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./string/test_string_match.lua", config);
        int64_t res = 0;
        Call(s, jit_type, "test_string_match", res);
        EXPECT_EQ(res, 2000);
    }

    FakeluaDeleteState(s);
}

TEST(test_string, test_string_gmatch) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./string/test_string_gmatch.lua", config);
        int64_t res = 0;
        Call(s, jit_type, "test_string_gmatch", res);
        EXPECT_EQ(res, 3000);
    }

    FakeluaDeleteState(s);
}

TEST(test_string, test_string_gsub) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./string/test_string_gsub.lua", config);
        int64_t res = 0;
        Call(s, jit_type, "test_string_gsub", res);
        EXPECT_EQ(res, 4000);
    }

    FakeluaDeleteState(s);
}

TEST(test_string, test_string_find_nospecials) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./string/test_string_find_nospecials.lua", config);
        int64_t res = 0;
        Call(s, jit_type, "test_string_find_nospecials", res);
        EXPECT_EQ(res, 1000) << "jit=" << JitTypeName(jit_type);
    }

    FakeluaDeleteState(s);
}

TEST(test_string, test_string_find_plain_truthiness) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./string/test_string_find_plain_truthiness.lua", config);
        int64_t res = 0;
        Call(s, jit_type, "test_string_find_plain_truthiness", res);
        EXPECT_EQ(res, 1000) << "jit=" << JitTypeName(jit_type);
    }

    FakeluaDeleteState(s);
}

TEST(test_string, test_string_gmatch_init) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./string/test_string_gmatch_init.lua", config);
        int64_t res = 0;
        Call(s, jit_type, "test_string_gmatch_init", res);
        EXPECT_EQ(res, 1000) << "jit=" << JitTypeName(jit_type);
    }

    FakeluaDeleteState(s);
}

TEST(test_string, test_string_gsub_percent1_whole_match) {
    // 用例内含 pcall 捕获 native 异常；各引擎用独立 state，避免跨引擎状态污染。
    for (auto jit_type: AllJitTypes()) {
        SCOPED_TRACE(::testing::Message() << "gsub-percent1 jit=" << JitTypeName(jit_type));
        State *s = FakeluaNewState();
        ASSERT_NE(s, nullptr);
        CompileConfig config;
        CompileFile(s, "./string/test_string_gsub_percent1_whole_match.lua", config);
        int64_t res = 0;
        Call(s, jit_type, "test_string_gsub_percent1_whole_match", res);
        EXPECT_EQ(res, 1000) << "jit=" << JitTypeName(jit_type);
        FakeluaDeleteState(s);
    }
}

TEST(test_string, test_string_pack_unpack) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./string/test_string_pack_unpack.lua", config);
        int64_t res = 0;
        Call(s, jit_type, "test_string_pack_unpack", res);
        EXPECT_EQ(res, 5000);
    }

    FakeluaDeleteState(s);
}

TEST(test_string, test_string_lua54_pack_errors) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileFile(s, "./string/test_string_lua54_pack_errors.lua", {});

    for (auto jit_type: AllJitTypes()) {
        int64_t count = -1;
        Call(s, jit_type, "test_string_byte_empty_count", count);
        EXPECT_EQ(count, 0);

        int64_t compat = -1;
        Call(s, jit_type, "test_string_pack_lua54", compat, static_cast<int64_t>(sizeof(int)), static_cast<int64_t>(sizeof(long)));
        EXPECT_EQ(compat, 0);
    }

    double res = 0;
    CallThrow(s, "test_string_byte_empty_bad_index", res);
    CallThrow(s, "test_string_pack_signed_overflow", res);
    CallThrow(s, "test_string_pack_unsigned_overflow", res);
    CallThrow(s, "test_string_pack_z_with_zero", res);
    CallThrow(s, "test_string_unpack_unfinished_z", res);
    CallThrow(s, "test_string_packsize_variable", res);
    CallThrow(s, "test_string_packsize_s_variable", res);
    CallThrow(s, "test_string_pack_bad_option", res);
    CallThrow(s, "test_string_pack_bad_align", res);
    int64_t padding = -1;
    CallAll(s, "test_string_packsize_padding", padding);
    EXPECT_EQ(padding, 0);
    FakeluaDeleteState(s);
}

TEST(test_string, test_string_charpattern) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./string/test_string_charpattern.lua", config);
        double res = 0;
        Call(s, jit_type, "test_string_charpattern", res);
        EXPECT_NEAR(res, 6000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_string, test_string_loadfile) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./string/test_string_loadfile.lua", config);
        double res = 0;
        Call(s, jit_type, "test_string_loadfile", res);
        EXPECT_NEAR(res, 7000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_string, test_string_format_p) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./string/test_string_format_p.lua", config);
        double res = 0;
        Call(s, jit_type, "test_string_format_p", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_string, test_string_rep_bad_sep) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    CompileFile(s, "./string/test_string_rep_bad_sep.lua", config);

    // TCC 是 C 编译器，不支持 C++ 异常传播，只测试 GCC 后端
    double res = 0;
    CallThrow(s, "test_string_rep_bad_sep", res);

    FakeluaDeleteState(s);
}

TEST(test_string, test_load_bad_arg) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    CompileFile(s, "./string/test_load_bad_arg.lua", config);

    // TCC 是 C 编译器，不支持 C++ 异常传播，只测试 GCC 后端
    double res = 0;
    CallThrow(s, "test_load_bad_arg", res);

    FakeluaDeleteState(s);
}

TEST(test_string, test_loadfile_bad_arg) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    CompileFile(s, "./string/test_loadfile_bad_arg.lua", config);

    // TCC 是 C 编译器，不支持 C++ 异常传播，只测试 GCC 后端
    double res = 0;
    CallThrow(s, "test_loadfile_bad_arg", res);

    FakeluaDeleteState(s);
}

TEST(test_string, test_pack_c_bad_arg) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    CompileFile(s, "./string/test_pack_c_bad_arg.lua", config);

    // TCC 是 C 编译器，不支持 C++ 异常传播，只测试 GCC 后端
    double res = 0;
    CallThrow(s, "test_pack_c_bad_arg", res);

    FakeluaDeleteState(s);
}

TEST(test_string, test_pack_i_bad_arg) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    CompileFile(s, "./string/test_pack_i_bad_arg.lua", config);

    // TCC 是 C 编译器，不支持 C++ 异常传播，只测试 GCC 后端
    double res = 0;
    CallThrow(s, "test_pack_i_bad_arg", res);

    FakeluaDeleteState(s);
}

TEST(test_string, test_pack_i16_throw) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./string/test_pack_i_bad_arg.lua", config);
    double res = 0;
    CallThrow(s, "test_pack_i16_throw", res);
    FakeluaDeleteState(s);
}

TEST(test_string, test_pack_c_huge_throw) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./string/test_pack_i_bad_arg.lua", config);
    double res = 0;
    CallThrow(s, "test_pack_c_huge_throw", res);
    FakeluaDeleteState(s);
}

TEST(test_string, test_format_huge_width) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./string/test_pack_i_bad_arg.lua", config);
    double res = 0;
    CallThrow(s, "test_format_huge_width", res);
    FakeluaDeleteState(s);
}

TEST(test_string, test_format_n_throw) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./string/test_pack_i_bad_arg.lua", config);
    double res = 0;
    CallThrow(s, "test_format_n_throw", res);
    FakeluaDeleteState(s);
}

TEST(test_string, test_packsize_z_bad_arg) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    CompileFile(s, "./string/test_packsize_z_bad_arg.lua", config);

    // TCC 是 C 编译器，不支持 C++ 异常传播，只测试 GCC 后端
    double res = 0;
    CallThrow(s, "test_packsize_z_bad_arg", res);

    FakeluaDeleteState(s);
}

TEST(test_string, test_format_q_bad_arg) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    CompileFile(s, "./string/test_format_q_bad_arg.lua", config);

    // TCC 是 C 编译器，不支持 C++ 异常传播，只测试 GCC 后端
    double res = 0;
    CallThrow(s, "test_format_q_bad_arg", res);

    FakeluaDeleteState(s);
}

TEST(test_string, test_gsub_bad_repl_bool) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    CompileFile(s, "./string/test_gsub_bad_repl_bool.lua", config);

    // TCC 是 C 编译器，不支持 C++ 异常传播，只测试 GCC 后端
    double res = 0;
    CallThrow(s, "test_gsub_bad_repl_bool", res);

    FakeluaDeleteState(s);
}

TEST(test_string, test_gsub_bad_table_value_bool) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./string/test_gsub_bad_table_value_bool.lua", config);

    // Lua 5.4：表值 false/nil 保留原匹配；true 仍是非法替换值（脚本内 pcall 校验）。
    // 三后端都跑：pcall 包 Lua 闭包可以捕获 native 异常。
    int64_t ret = 0;
    CallAll(s, "test_gsub_bad_table_value_bool", ret);
    EXPECT_EQ(ret, 1);

    FakeluaDeleteState(s);
}

TEST(test_string, test_gsub_bad_func_return_bool) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./string/test_gsub_bad_func_return_bool.lua", config);

    // Lua 5.4：替换函数返回 false/nil 保留原匹配；返回 true 仍报错。
    int64_t ret = 0;
    CallAll(s, "test_gsub_bad_func_return_bool", ret);
    EXPECT_EQ(ret, 1);

    FakeluaDeleteState(s);
}

TEST(test_string, test_format_s_types) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    CompileFile(s, "./string/test_format_s_types.lua", config);

    int64_t res = 0;
    CallAll(s, "test_format_s_types", res);
    EXPECT_EQ(res, 5000);

    FakeluaDeleteState(s);
}

TEST(test_string, test_gsub_negative_n) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    CompileFile(s, "./string/test_gsub_negative_n.lua", config);

    int64_t res = 0;
    CallAll(s, "test_gsub_negative_n", res);
    EXPECT_EQ(res, 5000);

    FakeluaDeleteState(s);
}

TEST(test_string, test_format_lua54_strict) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    CompileFile(s, "./string/test_format_lua54_strict.lua", config);

    int64_t res = 0;
    CallAll(s, "test_format_lua54_strict", res);
    EXPECT_EQ(res, 5000);

    FakeluaDeleteState(s);
}

TEST(test_string, test_format_s_bad_arg_table) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    CompileFile(s, "./string/test_format_s_bad_arg_table.lua", config);

    // TCC 是 C 编译器，不支持 C++ 异常传播，只测试 GCC 后端
    double res = 0;
    CallThrow(s, "test_format_s_bad_arg_table", res);

    FakeluaDeleteState(s);
}

TEST(test_string, test_format_p_bad_arg) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    CompileFile(s, "./string/test_format_p_bad_arg.lua", config);

    // TCC 是 C 编译器，不支持 C++ 异常传播，只测试 GCC 后端
    double res = 0;
    CallThrow(s, "test_format_p_bad_arg", res);

    FakeluaDeleteState(s);
}

TEST(test_string, test_format_p_bad_arg_table) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    CompileFile(s, "./string/test_format_p_bad_arg_table.lua", config);

    // TCC 是 C 编译器，不支持 C++ 异常传播，只测试 GCC 后端
    double res = 0;
    CallThrow(s, "test_format_p_bad_tbl", res);

    FakeluaDeleteState(s);
}

TEST(test_string, test_pack_c_bad_arg_table) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    CompileFile(s, "./string/test_pack_c_bad_arg_table.lua", config);

    // TCC 是 C 编译器，不支持 C++ 异常传播，只测试 GCC 后端
    double res = 0;
    CallThrow(s, "test_pack_c_bad_tbl", res);

    FakeluaDeleteState(s);
}

TEST(test_string, test_string_len_bad_arg) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    CompileFile(s, "./string/test_string_len_bad_arg.lua", config);

    // TCC 是 C 编译器，不支持 C++ 异常传播，只测试 GCC 后端
    double res = 0;
    CallThrow(s, "test_string_len_bad_arg", res);

    FakeluaDeleteState(s);
}

TEST(test_string, test_string_len_bad_arg_table) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    CompileFile(s, "./string/test_string_len_bad_arg_table.lua", config);

    // TCC 是 C 编译器，不支持 C++ 异常传播，只测试 GCC 后端
    double res = 0;
    CallThrow(s, "test_string_len_bad_tbl", res);

    FakeluaDeleteState(s);
}

TEST(test_string, test_string_reverse) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./string/test_string_reverse.lua", config);
        double res = 0;
        Call(s, jit_type, "test_string_reverse", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_string, test_string_rep_boundary) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./string/test_string_rep_boundary.lua", config);
        double res = 0;
        Call(s, jit_type, "test_string_rep_boundary", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_string, test_string_rep_2pow63) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    CompileFile(s, "./string/test_string_rep_boundary.lua", config);
    double res = 0;
    CallThrow(s, "test_string_rep_2pow63", res);
    CallThrow(s, "test_string_rep_nan", res);
    CallThrow(s, "test_string_rep_frac", res);

    FakeluaDeleteState(s);
}

TEST(test_string, test_string_byte_multi) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./string/test_string_byte_multi.lua", config);
        int64_t res = 0;
        Call(s, jit_type, "test_string_byte_multi", res);
        EXPECT_EQ(res, 5000);
    }

    FakeluaDeleteState(s);
}

TEST(test_string, test_string_boundary) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./string/test_string_boundary.lua", config);
        double res = 0;
        Call(s, jit_type, "test_string_boundary", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_string, test_string_sub_undeclared_var) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    // fmod 与 C 标准库 math.h 中的 fmod 同名。fakelua 不支持隐式全局：未声明的简单名
    // 在编译期直接报错——既不会静默求值为 nil，更不可能被当成 C 函数指针传给 string.sub。
    const std::string script = ReadLuaSource("./string/test_string_sub_undeclared_var.lua");

    try {
        CompileString(s, script, config);
        FAIL() << "expected CompileString to throw for undeclared variable fmod";
    } catch (const std::exception &e) {
        const std::string msg = e.what();
        EXPECT_NE(msg.find("unknown variable 'fmod'"), std::string::npos) << msg;
        EXPECT_NE(msg.find("no implicit globals"), std::string::npos) << msg;
    }

    FakeluaDeleteState(s);
}

// String edge case tests
TEST(test_string, pack_basic) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./string/test_string_edge.lua", config);
    int64_t ret = 0;
    CallAll(s, "test_pack_basic", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_string, packsize_basic) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./string/test_string_edge.lua", config);
    int64_t ret = 0;
    CallAll(s, "test_packsize_basic", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_string, unpack_basic) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./string/test_string_edge.lua", config);
    int64_t ret = 0;
    CallAll(s, "test_unpack_basic", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_string, find_plain) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./string/test_string_edge.lua", config);
    int64_t ret = 0;
    CallAll(s, "test_find_plain", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_string, gsub_replace) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./string/test_string_edge.lua", config);
    int64_t ret = 0;
    CallAll(s, "test_gsub_replace", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_string, gsub_count) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./string/test_string_edge.lua", config);
    int64_t ret = 0;
    CallAll(s, "test_gsub_count", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

// 测试 string.pack/packsize 更多覆盖
// All normal tests use TCC backend
TEST(test_string, pack_coverage) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./string/test_string_pack.lua", config);
    int64_t ret = 0;
    // All normal tests use TCC
    CallAll(s, "StringPack.test_pack_various_sizes", ret);
    EXPECT_EQ(ret, 1);
    ret = 0;
    CallAll(s, "StringPack.test_pack_integers", ret);
    EXPECT_EQ(ret, 1);
    ret = 0;
    CallAll(s, "StringPack.test_pack_int64", ret);
    EXPECT_EQ(ret, 1);
    ret = 0;
    CallAll(s, "StringPack.test_pack_float_double", ret);
    EXPECT_EQ(ret, 1);
    ret = 0;
    CallAll(s, "StringPack.test_pack_z", ret);
    EXPECT_EQ(ret, 1);
    ret = 0;
    CallAll(s, "StringPack.test_pack_c", ret);
    EXPECT_EQ(ret, 1);
    ret = 0;
    CallAll(s, "StringPack.test_pack_X", ret);
    EXPECT_EQ(ret, 1);
    ret = 0;
    CallAll(s, "StringPack.test_pack_endian", ret);
    EXPECT_EQ(ret, 1);
    ret = 0;
    CallAll(s, "StringPack.test_pack_align", ret);
    EXPECT_EQ(ret, 1);
    ret = 0;
    CallAll(s, "StringPack.test_packsize_various", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

// 测试 string.pack 更多格式和边界 (使用已存在的 test_string_pack.lua 中的函数)
// All normal tests use TCC backend
TEST(test_string, pack_advanced) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./string/test_string_pack.lua", config);
    int64_t ret = 0;
    // All normal tests use TCC
    CallAll(s, "StringPack.test_pack_X", ret);
    EXPECT_EQ(ret, 1);
    ret = 0;
    CallAll(s, "StringPack.test_pack_endian", ret);
    EXPECT_EQ(ret, 1);
    ret = 0;
    CallAll(s, "StringPack.test_pack_align", ret);
    EXPECT_EQ(ret, 1);
    ret = 0;
    CallAll(s, "StringPack.test_packsize_various", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_string, algorithm) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./string/test_string_algorithm.lua", config);
    int64_t ret = 0;
    CallAll(s, "test_string_algorithm", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_string, split_empty_sep) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./string/test_string_algorithm.lua", config);
    int64_t ret = 0;
    CallThrow(s, "test_split_empty_sep", ret);
    FakeluaDeleteState(s);
}

TEST(test_string, replace_empty_from) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./string/test_string_algorithm.lua", config);
    int64_t ret = 0;
    CallThrow(s, "test_replace_empty_from", ret);
    FakeluaDeleteState(s);
}

TEST(test_string, test_string_optnil) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./string/test_string_optnil.lua", config);
        int64_t res = 0;
        Call(s, jit_type, "test_string_optnil", res);
        EXPECT_EQ(res, 1146LL);
    }

    FakeluaDeleteState(s);
}

TEST(test_string, test_string_optint) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./string/test_string_optint.lua", config);
        int64_t res = 0;
        Call(s, jit_type, "test_string_optint", res);
        EXPECT_EQ(res, 5000LL);
    }

    FakeluaDeleteState(s);
}

TEST(test_string, plan_12_to_19_regressions) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./string/test_string_plan_12_19.lua", config);
        int64_t res = 0;
        int64_t expected_int_sz = static_cast<int64_t>(sizeof(int));
        int64_t expected_long_sz = static_cast<int64_t>(sizeof(long));
        Call(s, jit_type, "test_plan_12_19", res, expected_int_sz, expected_long_sz);
        EXPECT_EQ(res, 1900LL);
    }

    FakeluaDeleteState(s);
}

TEST(test_string, cov_string_escapes_and_ops) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./string/test_string_escapes_and_ops.lua", config);
        double res = 0;
        Call(s, jit_type, "test_string_escapes", res);
        EXPECT_EQ(res, 0.0) << "jit=" << JitTypeName(jit_type);
        Call(s, jit_type, "test_string_ops_extra", res);
        EXPECT_EQ(res, 0.0) << "jit=" << JitTypeName(jit_type);
    }
    FakeluaDeleteState(s);
}

TEST(test_string, argument_arity_contracts) {
    FakeluaStateGuard state;
    CompileFile(state.GetState(), "./string/test_string_argument_contracts.lua", {});
    int64_t result = 0;
    CallAll(state.GetState(), "test_string_missing_arguments", result);
    EXPECT_EQ(result, 1);
}

TEST(test_string, integer_and_format_contracts) {
    FakeluaStateGuard state;
    CompileFile(state.GetState(), "./string/test_string_argument_contracts.lua", {});
    int64_t result = 0;
    CallAll(state.GetState(), "test_string_integer_and_format_contracts", result);
    EXPECT_EQ(result, 1);
}

TEST(test_string, binary_roundtrips_all_integer_widths) {
    FakeluaStateGuard state;
    CompileFile(state.GetState(), "./string/test_string_binary_boundaries.lua", {});
    int64_t result = 0;
    CallAll(state.GetState(), "test_string_binary_roundtrips", result);
    EXPECT_EQ(result, 1);
}

TEST(test_string, binary_format_validation) {
    FakeluaStateGuard state;
    CompileFile(state.GetState(), "./string/test_string_binary_boundaries.lua", {});
    int64_t result = 0;
    CallAll(state.GetState(), "test_string_binary_rejects_invalid_formats", result);
    EXPECT_EQ(result, 1);
}

TEST(test_string, runtime_string_intrinsics_accept_host_strings_and_numeric_coercion) {
    FakeluaStateGuard state;
    RegisterNativeFunction(state.GetState(), "runtime_string_value", 1, false, [](State *s, CVar *args, int) {
        if (args[0].type_ == static_cast<int>(VarType::String) || args[0].type_ == static_cast<int>(VarType::StringId)) return inter::NativeToFakeluaString(s, inter::CVarToString(args[0], ""));
        return args[0];
    });
    CompileFile(state.GetState(), "./string/test_string_runtime_intrinsics.lua", {});
    for (auto backend: AllJitTypes()) {
        SCOPED_TRACE(JitTypeName(backend));
        int64_t result = 0;
        Call(state.GetState(), backend, "test_runtime_string_intrinsics", result);
        EXPECT_EQ(result, 1);
    }
}

TEST(test_string, dump_load_preserves_scalar_captures_and_loaded_error_handlers) {
    for (auto backend: AllJitTypes()) {
        SCOPED_TRACE(JitTypeName(backend));
        FakeluaStateGuard state;
        CompileFile(state.GetState(), "./string/test_string_dump_scalar_captures.lua", {});
        int64_t result = 0;
        Call(state.GetState(), backend, "test_dump_scalar_captures", result);
        EXPECT_EQ(result, 1);
    }
}

TEST(test_string, decimal_and_hex_escapes_follow_lua) {
    FakeluaStateGuard state;
    SetDebugLogLevel(state.GetState(), LogLevel::Off);
    CompileConfig cfg;
    cfg.debug_mode = false;
    ASSERT_NO_THROW(CompileString(state.GetState(), ReadLuaSource("./string/test_string_decimal_and_hex_escapes.lua"), cfg));
    for (auto backend: AllJitTypes()) {
        int64_t result = -1;
        Call(state.GetState(), backend, "escapes", result);
        EXPECT_EQ(result, 0) << JitTypeName(backend);
    }
    for (const char *src: {"./string/test_string_hex_escape_missing_digits.lua", "./string/test_string_hex_escape_single_digit.lua", "./string/test_string_hex_escape_non_hex_digits.lua"}) {
        FakeluaStateGuard bad;
        SetDebugLogLevel(bad.GetState(), LogLevel::Off);
        try {
            CompileString(bad.GetState(), ReadLuaSource(src), cfg);
            FAIL() << src;
        } catch (const std::exception &e) {
            EXPECT_NE(std::string(e.what()).find("invalid hexadecimal escape"), std::string::npos) << e.what();
        }
    }
    FakeluaStateGuard decimal;
    SetDebugLogLevel(decimal.GetState(), LogLevel::Off);
    try {
        CompileString(decimal.GetState(), ReadLuaSource("./string/test_string_decimal_escape_too_large.lua"), cfg);
        FAIL() << "\\256 should be too large";
    } catch (const std::exception &e) {
        EXPECT_NE(std::string(e.what()).find("decimal escape too large"), std::string::npos) << e.what();
    }
}

TEST(test_string, alignment_lookahead_zero_hex_and_position_capture_replacements) {
    FakeluaStateGuard state;
    CompileFile(state.GetState(), "./string/test_string_binary_boundaries.lua", {});
    int64_t result = 0;
    CallAll(state.GetState(), "test_additional_format_and_capture_contracts", result);
    EXPECT_EQ(result, 1);
}

TEST(test_string, utf8_escapes_follow_lua54) {
    FakeluaStateGuard state;
    SetDebugLogLevel(state.GetState(), LogLevel::Off);
    CompileConfig cfg;
    cfg.debug_mode = false;
    ASSERT_NO_THROW(CompileString(state.GetState(), ReadLuaSource("./string/test_string_utf8_escapes.lua"), cfg));
    for (auto backend: AllJitTypes()) {
        int64_t result = -1;
        Call(state.GetState(), backend, "utf8_escapes", result);
        EXPECT_EQ(result, 0) << JitTypeName(backend);
    }

    struct BadCase {
        const char *src;
        const char *needle;
    };
    const BadCase bad_cases[] = {
            {"./string/test_string_utf8_escape_bare_u.lua", "missing '{'"},
            {"./string/test_string_utf8_escape_without_braces.lua", "missing '{'"},
            {"./string/test_string_utf8_escape_empty_braces.lua", "hexadecimal digit expected"},
            {"./string/test_string_utf8_escape_unclosed_brace.lua", "missing '}'"},
            {"./string/test_string_utf8_escape_non_hex_in_braces.lua", "missing '}'"},
            {"./string/test_string_utf8_escape_value_just_too_large.lua", "UTF-8 value too large"},
            {"./string/test_string_utf8_escape_value_overflow.lua", "UTF-8 value too large"},
    };
    for (const auto &bc: bad_cases) {
        FakeluaStateGuard bad;
        SetDebugLogLevel(bad.GetState(), LogLevel::Off);
        try {
            CompileString(bad.GetState(), ReadLuaSource(bc.src), cfg);
            FAIL() << bc.src;
        } catch (const std::exception &e) {
            EXPECT_NE(std::string(e.what()).find(bc.needle), std::string::npos) << bc.src << " -> " << e.what();
        }
    }
}

TEST(test_string, long_strings_multilevel_and_unfinished) {
    FakeluaStateGuard state;
    SetDebugLogLevel(state.GetState(), LogLevel::Off);
    CompileConfig cfg;
    cfg.debug_mode = false;
    const std::string src = std::string(ReadLuaSource("./string/test_string_long_strings_multilevel.lua")) + ReadLuaSource("./string/test_string_long_string_crlf_normalization.lua");
    ASSERT_NO_THROW(CompileString(state.GetState(), src, cfg));
    for (auto backend: AllJitTypes()) {
        int64_t r1 = -1;
        int64_t r2 = -1;
        Call(state.GetState(), backend, "long_strings", r1);
        Call(state.GetState(), backend, "crlf_long", r2);
        EXPECT_EQ(r1, 0) << JitTypeName(backend);
        EXPECT_EQ(r2, 0) << JitTypeName(backend);
    }

    for (const char *bad_src: {
                 "./string/test_string_unterminated_long_string.lua",
                 "./string/test_string_unterminated_level_one_long_string.lua",
                 "./string/test_string_long_string_closer_level_too_low.lua",
                 "./string/test_string_long_string_closer_level_too_high.lua",
                 "./string/test_string_long_string_truncated_closer.lua",
         }) {
        FakeluaStateGuard bad;
        SetDebugLogLevel(bad.GetState(), LogLevel::Off);
        try {
            CompileString(bad.GetState(), ReadLuaSource(bad_src), cfg);
            FAIL() << bad_src;
        } catch (const std::exception &e) {
            EXPECT_NE(std::string(e.what()).find("unfinished long string"), std::string::npos) << bad_src << " -> " << e.what();
        }
    }
}

TEST(test_string, colon_pack_unpack_packsize) {
    FakeluaStateGuard state;
    SetDebugLogLevel(state.GetState(), LogLevel::Off);
    CompileConfig cfg;
    cfg.debug_mode = false;
    ASSERT_NO_THROW(CompileString(state.GetState(), ReadLuaSource("./string/test_string_colon_pack_unpack_packsize.lua"), cfg));
    for (auto backend: AllJitTypes()) {
        int64_t result = -1;
        Call(state.GetState(), backend, "test_colon_pack", result);
        EXPECT_EQ(result, 0) << JitTypeName(backend);
    }
}

TEST(test_string, format_missing_args_nul_modifiers_and_q_modifiers) {
    FakeluaStateGuard state;
    SetDebugLogLevel(state.GetState(), LogLevel::Off);
    CompileConfig cfg;
    cfg.debug_mode = false;
    ASSERT_NO_THROW(CompileString(state.GetState(), ReadLuaSource("./string/test_string_format_missing_args_and_modifiers.lua"), cfg));
    for (auto backend: AllJitTypes()) {
        int64_t result = -1;
        Call(state.GetState(), backend, "test_format_edges", result);
        EXPECT_EQ(result, 0) << JitTypeName(backend);
    }
}

TEST(test_string, format_quoted_escapes_signed_pack_and_multi_vararg) {
    FakeluaStateGuard guard;
    State *s = guard.GetState();
    CompileString(s, ReadLuaSource("./string/test_format_q_signed_pack_vararg.lua"),
                  {});
    int64_t r = 0;
    CallAll(s, "StrExtra.test_q_and_signed_pack", r);
    EXPECT_EQ(r, 1);
}

TEST(test_string, load_closure_with_escaped_string_upvalue) {
    FakeluaStateGuard state;
    CompileString(state.GetState(), ReadLuaSource("./string/test_load_escaped_string_upvalue.lua"), {});
    int64_t r = 0;
    Call(state.GetState(), JIT_TCC, "test_load_escaped_upvalue", r);
    EXPECT_EQ(r, 1);
}

TEST(test_string, restored_dumped_closures_evaluate_scalar_and_string_captures) {
    FakeluaStateGuard state;
    CompileString(state.GetState(), ReadLuaSource("./string/test_restored_dump_captures.lua"),
                  {});
    int64_t result = 0;
    CallAll(state.GetState(), "test_restored_dump_captures", result);
    EXPECT_EQ(result, 1);
}

TEST(test_string, gsub_function_replacement_results_are_normalized) {
    FakeluaStateGuard state;
    CompileString(state.GetState(), ReadLuaSource("./string/test_gsub_function_replacement_results.lua"),
                  {});
    int64_t result = 0;
    CallAll(state.GetState(), "test_gsub_replacement_results", result);
    EXPECT_EQ(result, 1);
}

TEST(test_string, load_of_truncated_or_unknown_typed_dumped_upvalues_falls_back_to_nil) {
    FakeluaStateGuard state;
    CompileString(state.GetState(), ReadLuaSource("./string/test_truncated_dump_upvalues.lua"),
                  {});
    int64_t result = 0;
    CallAll(state.GetState(), "test_truncated_dump_upvalues", result);
    EXPECT_EQ(result, 1);
}

TEST(test_string, pack_and_unpack_reject_overflowing_size_digits_in_format) {
    FakeluaStateGuard state;
    CompileString(state.GetState(), ReadLuaSource("./string/test_pack_overflowing_size_digits.lua"),
                  {});
    int64_t result = 0;
    CallAll(state.GetState(), "test_pack_overflowing_sizes", result);
    EXPECT_EQ(result, 7);
}

TEST(test_string, pattern_with_thousands_of_nested_optional_items_hits_match_depth_limit) {
    FakeluaStateGuard state;
    CompileString(state.GetState(), ReadLuaSource("./string/test_pattern_match_depth_limit.lua"),
                  {});
    int64_t result = 0;
    CallAll(state.GetState(), "test_pattern_match_depth_limit", result);
    EXPECT_EQ(result, 1);
}

TEST(test_string, gsub_function_replacement_returning_function_is_rejected) {
    FakeluaStateGuard state;
    CompileString(state.GetState(), ReadLuaSource("./string/test_gsub_replacement_returns_function.lua"),
                  {});
    int64_t result = 0;
    CallAll(state.GetState(), "test_gsub_returns_function", result);
    EXPECT_EQ(result, 1);
}

TEST(test_string, optional_item_backtracks_when_greedy_match_of_following_items_fails) {
    FakeluaStateGuard state;
    State *s = state.GetState();
    CompileConfig config;
    config.disable_jit[JIT_TCC] = true;
    config.disable_jit[JIT_GCC] = true;
    CompileString(s, ReadLuaSource("./string/test_pattern_optional_backtrack.lua"),
                  config);
    int64_t r = 0;
    Call(s, JIT_INTERP, "PatternOptionalBacktrack.run_optional_backtrack", r);
    EXPECT_EQ(r, 1);
}

TEST(test_string, position_capture_back_reference_matches_only_at_recorded_position) {
    FakeluaStateGuard state;
    State *s = state.GetState();
    CompileConfig config;
    config.disable_jit[JIT_TCC] = true;
    config.disable_jit[JIT_GCC] = true;
    CompileString(s, ReadLuaSource("./string/test_pattern_position_capture.lua"),
                  config);
    int64_t r = 0;
    Call(s, JIT_INTERP, "PatternPositionCapture.run_position_capture", r);
    EXPECT_EQ(r, 1);
}

TEST(test_string, string_compare_lexicographic_unsigned_bytes) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./string/test_string_compare_lexicographic_unsigned_bytes.lua", config);
    for (auto jit_type: AllJitTypes()) {
        int64_t res = 0;
        Call(s, jit_type, "test_string_compare_lexicographic_unsigned_bytes", res);
        EXPECT_EQ(res, 100) << JitTypeName(jit_type);
    }
    FakeluaDeleteState(s);
}

TEST(test_string, string_compare_rejects_non_string_arguments) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./string/test_string_compare_rejects_non_string_arguments.lua", config);
    for (auto jit_type: AllJitTypes()) {
        int64_t res = 0;
        Call(s, jit_type, "test_string_compare_rejects_non_string_arguments", res);
        EXPECT_EQ(res, 100) << JitTypeName(jit_type);
    }
    FakeluaDeleteState(s);
}

TEST(test_string, pack_unpack_size_t_roundtrip) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./string/test_string_pack_unpack_size_t.lua", config);
    int64_t ret = 0;
    CallAll(s, "test_string_pack_unpack_size_t", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_string, format_rejects_malformed_modifiers_non_numeric_floats_and_string_pointer) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./string/test_string_format_validation_and_pointer.lua", config);
    int64_t ret = 0;
    CallAll(s, "test_string_format_validation_and_pointer", ret);
    EXPECT_EQ(ret, 100);
    FakeluaDeleteState(s);
}
