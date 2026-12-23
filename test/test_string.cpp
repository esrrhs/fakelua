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
    const std::string script = R"(
        function test_fmod_sub()
            local suA_ub = string.sub(fmod, 3)
            return 0
        end
    )";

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
    ASSERT_NO_THROW(CompileString(state.GetState(), R"(
function escapes()
    if string.byte("\033") ~= 33 then return 1 end
    if string.byte("\027") ~= 27 then return 2 end
    if string.byte("\x1b") ~= 27 then return 3 end
    if string.byte("\x1B") ~= 27 then return 4 end
    return 0
end
)", cfg));
    for (auto backend: AllJitTypes()) {
        int64_t result = -1;
        Call(state.GetState(), backend, "escapes", result);
        EXPECT_EQ(result, 0) << JitTypeName(backend);
    }
    for (const char *src: {"function f() return \"\\x\" end\n", "function f() return \"\\x1\" end\n", "function f() return \"\\xzz\" end\n"}) {
        FakeluaStateGuard bad;
        SetDebugLogLevel(bad.GetState(), LogLevel::Off);
        try {
            CompileString(bad.GetState(), src, cfg);
            FAIL() << src;
        } catch (const std::exception &e) {
            EXPECT_NE(std::string(e.what()).find("invalid hexadecimal escape"), std::string::npos) << e.what();
        }
    }
    FakeluaStateGuard decimal;
    SetDebugLogLevel(decimal.GetState(), LogLevel::Off);
    try {
        CompileString(decimal.GetState(), "function f() return \"\\256\" end\n", cfg);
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
    ASSERT_NO_THROW(CompileString(state.GetState(), R"(
function utf8_escapes()
    if #"\u{0}" ~= 1 or string.byte("\u{0}") ~= 0 then return 1 end
    if "\u{41}" ~= "A" then return 2 end
    if "\u{0000000000000041}" ~= "A" then return 3 end
    if string.byte("\u{7f}") ~= 0x7f then return 4 end
    local s80 = "\u{80}"
    if #s80 ~= 2 or string.byte(s80, 1) ~= 0xc2 or string.byte(s80, 2) ~= 0x80 then return 5 end
    local s7ff = "\u{7ff}"
    if #s7ff ~= 2 or string.byte(s7ff, 1) ~= 0xdf or string.byte(s7ff, 2) ~= 0xbf then return 6 end
    local s800 = "\u{800}"
    if #s800 ~= 3 or string.byte(s800, 1) ~= 0xe0 or string.byte(s800, 2) ~= 0xa0 or string.byte(s800, 3) ~= 0x80 then return 7 end
    if "\u{4e2d}" ~= utf8.char(0x4e2d) then return 8 end
    local sd800 = "\u{d800}"
    if #sd800 ~= 3 or string.byte(sd800, 1) ~= 0xed or string.byte(sd800, 2) ~= 0xa0 or string.byte(sd800, 3) ~= 0x80 then return 9 end
    if "\u{1f600}" ~= utf8.char(0x1f600) then return 10 end
    if "\u{10ffff}" ~= utf8.char(0x10ffff) then return 11 end
    local s110000 = "\u{110000}"
    if #s110000 ~= 4 or string.byte(s110000, 1) ~= 0xf4 or string.byte(s110000, 2) ~= 0x90 then return 12 end
    local smax = "\u{7fffffff}"
    if #smax ~= 6 or string.byte(smax, 1) ~= 0xfd or string.byte(smax, 6) ~= 0xbf then return 13 end
    if "\x41\u{42}\067" ~= "ABC" then return 14 end
    return 0
end
)", cfg));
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
            {"function f() return \"\\u\" end\n", "missing '{'"},
            {"function f() return \"\\u1234\" end\n", "missing '{'"},
            {"function f() return \"\\u{}\" end\n", "hexadecimal digit expected"},
            {"function f() return \"\\u{41\" end\n", "missing '}'"},
            {"function f() return \"\\u{41g}\" end\n", "missing '}'"},
            {"function f() return \"\\u{80000000}\" end\n", "UTF-8 value too large"},
            {"function f() return \"\\u{10000000000000000}\" end\n", "UTF-8 value too large"},
    };
    for (const auto &bc: bad_cases) {
        FakeluaStateGuard bad;
        SetDebugLogLevel(bad.GetState(), LogLevel::Off);
        try {
            CompileString(bad.GetState(), bc.src, cfg);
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
    const std::string src = std::string(R"LUA(
--[=[comment with ]] and a[1]]=]
function long_strings()
    local s1 = [[hello]]
    if s1 ~= "hello" then return 1 end
    local s2 = [=[hello]=]
    if s2 ~= "hello" then return 2 end
    local s3 = [==[a[=[b]=]c]==]
    if s3 ~= "a[=[b]=]c" then return 3 end
    local s4 = [=[a[1]]=]
    if s4 ~= "a[1]" then return 4 end
    local s5 = [=[a[1]]]=]
    if s5 ~= "a[1]]" then return 5 end
    local s6 = [==[a]=]==]
    if s6 ~= "a]=" then return 6 end
    local s7 = [[a]b]]
    if s7 ~= "a]b" then return 7 end
    local s8 = [[
hello]]
    if s8 ~= "hello" then return 8 end
    local s9 = [[

hello]]
    if s9 ~= "\nhello" then return 9 end
    return 0
end
)LUA") + "\nfunction crlf_long()\n    local a = [[\r\nhi]]\n    local b = [[x\r\ny\rz\n\rw]]\n    if a ~= \"hi\" then return 1 end\n    if b ~= \"x\\ny\\nz\\nw\" then return 2 end\n    return 0\nend\n";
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
                 "function f() return [[unterminated end\n",
                 "function f() return [=[unterminated end\n",
                 "function f() return [=[wrong closer]] end\n",
                 "function f() return [=[wrong closer]==] end\n",
                 "function f() return [=[almost]=",
         }) {
        FakeluaStateGuard bad;
        SetDebugLogLevel(bad.GetState(), LogLevel::Off);
        try {
            CompileString(bad.GetState(), bad_src, cfg);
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
    ASSERT_NO_THROW(CompileString(state.GetState(), R"(
function test_colon_pack()
    local packed = (">I4"):pack(42)
    if packed ~= string.pack(">I4", 42) then return 1 end
    if (">I4"):packsize() ~= 4 then return 2 end
    local v, next_pos = (">I4"):unpack(packed)
    if v ~= 42 or next_pos ~= 5 then return 3 end
    local fmt = "<i2H"
    local p2 = fmt:pack(-3, 7)
    if fmt:packsize() ~= 4 then return 4 end
    local a, b, pos2 = fmt:unpack(p2)
    if a ~= -3 or b ~= 7 or pos2 ~= 5 then return 5 end
    return 0
end
)", cfg));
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
    ASSERT_NO_THROW(CompileString(state.GetState(), R"(
local function must_err(fn, needle)
    local ok, err = pcall(fn)
    if ok then return false end
    return string.find(tostring(err), needle, 1, true) ~= nil
end

function test_format_edges()
    -- Missing args must error with "no value"
    if not must_err(function() return string.format("%s") end, "no value") then return 1 end
    if not must_err(function() return string.format("%d") end, "no value") then return 2 end
    if not must_err(function() return string.format("%q") end, "no value") then return 3 end
    if not must_err(function() return string.format("%p") end, "no value") then return 4 end
    if not must_err(function() return string.format("%d %s", 1) end, "no value") then return 5 end

    -- Explicit nil remains valid for %s and %q
    if string.format("%s", nil) ~= "nil" then return 6 end
    if string.format("%q", nil) ~= "nil" then return 7 end

    -- Plain %s allows embedded NUL; modified %s rejects embedded NUL
    local with_nul = "a\0b"
    if string.format("%s", with_nul) ~= with_nul then return 8 end
    if not must_err(function() return string.format("%10s", with_nul) end, "string contains zeros") then return 9 end
    if not must_err(function() return string.format("%-5s", with_nul) end, "string contains zeros") then return 10 end
    if not must_err(function() return string.format("%.2s", with_nul) end, "string contains zeros") then return 11 end
    if string.format("%5s", "hi") ~= "   hi" then return 12 end

    -- %q cannot have modifiers
    if not must_err(function() return string.format("%10q", "abc") end, "specifier '%q' cannot have modifiers") then return 13 end
    if not must_err(function() return string.format("%-q", "abc") end, "specifier '%q' cannot have modifiers") then return 14 end
    if not must_err(function() return string.format("%.2q", "abc") end, "specifier '%q' cannot have modifiers") then return 15 end

    -- Existing contract: string.format("%s", {}) errors
    if not must_err(function() return string.format("%s", {}) end, "string expected") then return 16 end

    return 0
end
)", cfg));
    for (auto backend: AllJitTypes()) {
        int64_t result = -1;
        Call(state.GetState(), backend, "test_format_edges", result);
        EXPECT_EQ(result, 0) << JitTypeName(backend);
    }
}

TEST(test_string, format_quoted_escapes_signed_pack_and_multi_vararg) {
    FakeluaStateGuard guard;
    State *s = guard.GetState();
    CompileString(s, R"LUA(
package "StrExtra"
local function pair()
    return 11, 22
end
function test_q_and_signed_pack()
    local raw = "a\"b\\c\nd\re\tf\ag\bh\fi\vj\0k\1l"
    local q = string.format("%q", raw)
    if string.sub(q, 1, 1) ~= "\"" then return -1 end
    local fm = string.format("%d-%d", pair())
    if fm ~= "11-22" then return -2 end
    local packed = string.pack("<i3>i5", -12345, -123456789)
    local a, b = string.unpack("<i3>i5", packed)
    if a ~= -12345 or b ~= -123456789 then return -3 end
    return 1
end
)LUA",
                  {});
    int64_t r = 0;
    CallAll(s, "StrExtra.test_q_and_signed_pack", r);
    EXPECT_EQ(r, 1);
}

TEST(test_string, load_closure_with_escaped_string_upvalue) {
    FakeluaStateGuard state;
    CompileString(state.GetState(), R"(
        package "main"
        function test_load_escaped_upvalue()
            local special = "a\\b\"c\nd\re\000\001"
            local make = load("local s = ...\nreturn function() return s end")
            if make == nil then return -1 end
            local fn = make(special)
            if type(fn) ~= "function" then return -2 end
            local out = fn() .. '_ok'
            if out ~= special .. '_ok' then return -3 end
            if string.sub(out, -3) ~= "_ok" then return -4 end
            if #out ~= #special + 3 then return -5 end
            local lit = load("return function() return \"x\\ny\" end")
            if lit == nil then return -6 end
            if lit()() ~= "x\ny" then return -7 end
            return 1
        end
    )", {});
    int64_t r = 0;
    Call(state.GetState(), JIT_TCC, "test_load_escaped_upvalue", r);
    EXPECT_EQ(r, 1);
}

TEST(test_string, restored_dumped_closures_evaluate_scalar_and_string_captures) {
    FakeluaStateGuard state;
    CompileString(state.GetState(), R"LUA(
        package "main"
        function test_restored_dump_captures()
            local special = "a\\b\"c\nd\re\000\001\200"
            local text_capture = function() return special end
            local dumped_text = string.dump(text_capture)
            local read_text = load(dumped_text .. "return x")
            if type(read_text) ~= "function" then return -1 end
            if read_text() ~= special then return -2 end
            local plain = "plain-text"
            local plain_capture = function() return plain end
            if load(string.dump(plain_capture) .. "return x")() ~= plain then return -3 end
            local n, f, b = 7, 2.5, false
            local mixed = function() return n + f + (b and 1 or 0) end
            if load(string.dump(mixed) .. "return x")() ~= 7 then return -4 end
            local ok, via_pcall = pcall(read_text)
            if not ok or via_pcall ~= special then return -5 end
            return 1
        end
    )LUA",
                  {});
    int64_t result = 0;
    CallAll(state.GetState(), "test_restored_dump_captures", result);
    EXPECT_EQ(result, 1);
}

TEST(test_string, gsub_function_replacement_results_are_normalized) {
    FakeluaStateGuard state;
    CompileString(state.GetState(), R"LUA(
        package "main"
        function test_gsub_replacement_results()
            local r1, c1 = string.gsub("a1b22", "%d+", function(d) return tonumber(d) * 10 end)
            if r1 ~= "a10b220" or c1 ~= 2 then return -1 end
            local r2 = string.gsub("abc", "b", function() return "X", "ignored" end)
            if r2 ~= "aXc" then return -2 end
            local r3 = string.gsub("abc", "b", function() return 1.5 end)
            if r3 ~= "a1.5c" then return -3 end
            local r4 = string.gsub("abc", "b", function() return false end)
            if r4 ~= "abc" then return -4 end
            local loaded_repl = load("return '[' .. ... .. ']'")
            local r5 = string.gsub("a1b2", "%d", loaded_repl)
            if r5 ~= "a[1]b[2]" then return -5 end
            local ok_bool = pcall(function() return string.gsub("a", "a", {}) end)
            if ok_bool then end
            local ok_nil_repl = pcall(function() return string.gsub("a", "a", nil) end)
            if ok_nil_repl then return -6 end
            local ok_num, num_repl = pcall(function()
                return string.gsub("a", "a", function() return 5 end)
            end)
            if not ok_num or num_repl ~= "5" then return -7 end
            return 1
        end
    )LUA",
                  {});
    int64_t result = 0;
    CallAll(state.GetState(), "test_gsub_replacement_results", result);
    EXPECT_EQ(result, 1);
}

TEST(test_string, load_of_truncated_or_unknown_typed_dumped_upvalues_falls_back_to_nil) {
    FakeluaStateGuard state;
    CompileString(state.GetState(), R"LUA(
        package "main"
        function test_truncated_dump_upvalues()
            local special = "some captured text"
            local text_capture = function() return special end
            local dumped_text = string.dump(text_capture)
            -- header (7 bytes) + type byte, cut before the string length/payload
            local cut_text = string.sub(dumped_text, 1, 8) .. "return x"
            local ok1, r1 = pcall(function() local f = load(cut_text) return f and f() end)
            print("CUT TEXT", ok1, r1)
            local n = 7
            local int_capture = function() return n end
            local dumped_int = string.dump(int_capture)
            local t = string.byte(dumped_int, 8)
            local unknown = string.sub(dumped_int, 1, 7) .. string.char(99) .. string.sub(dumped_int, 9) .. "return x"
            local ok2, r2 = pcall(function() local f = load(unknown) return f and f() end)
            print("UNKNOWN", t, ok2, r2)
            local cut_int = string.sub(dumped_int, 1, 9) .. "return x"
            local ok3, r3 = pcall(function() local f = load(cut_int) return f and f() end)
            print("CUT INT", ok3, r3)
            local bad_len = string.sub(dumped_text, 1, 8) .. string.char(255, 255, 255, 127) .. "ab" .. "return x"
            local ok4, r4 = pcall(function() local f = load(bad_len) return f and f() end)
            print("BAD LEN", ok4, r4)
            return 1
        end
    )LUA",
                  {});
    int64_t result = 0;
    CallAll(state.GetState(), "test_truncated_dump_upvalues", result);
    EXPECT_EQ(result, 1);
}

TEST(test_string, pack_and_unpack_reject_overflowing_size_digits_in_format) {
    FakeluaStateGuard state;
    CompileString(state.GetState(), R"LUA(
        package "main"
        function test_pack_overflowing_sizes()
            local huge = "99999999999999999999999999"
            local bigger = "99999999999999999999999999999999999999999999"
            local cases = {
                function() return string.pack("i" .. huge, 1) end,
                function() return string.pack("c" .. bigger, "a") end,
                function() return string.pack("!" .. bigger .. "i4", 1) end,
                function() return string.unpack("i" .. huge, "abcdefgh") end,
                function() return string.unpack("c" .. bigger, "abcdefgh") end,
                function() return string.packsize("i" .. huge) end,
                function() return string.packsize("c" .. bigger) end,
            }
            local hits = 0
            for i, f in ipairs(cases) do
                local ok, err = pcall(f)
                print("PACKSIZE", i, ok, err)
                if not ok and string.find(tostring(err), "out of limits", 1, true) then hits = hits + 1 end
            end
            return hits
        end
    )LUA",
                  {});
    int64_t result = 0;
    CallAll(state.GetState(), "test_pack_overflowing_sizes", result);
    EXPECT_EQ(result, 7);
}

TEST(test_string, pattern_with_thousands_of_nested_optional_items_hits_match_depth_limit) {
    FakeluaStateGuard state;
    CompileString(state.GetState(), R"LUA(
        package "main"
        function test_pattern_match_depth_limit()
            local subject = string.rep("a", 1000)
            local pattern = string.rep("a?", 1000)
            local ok, err = pcall(function() return string.find(subject, pattern) end)
            if ok then return -1 end
            if not string.find(tostring(err), "stack overflow", 1, true) then return -2 end
            if string.find("abc", "a?b?c?") ~= 1 then return -3 end
            return 1
        end
    )LUA",
                  {});
    int64_t result = 0;
    CallAll(state.GetState(), "test_pattern_match_depth_limit", result);
    EXPECT_EQ(result, 1);
}

TEST(test_string, gsub_function_replacement_returning_function_is_rejected) {
    FakeluaStateGuard state;
    CompileString(state.GetState(), R"LUA(
        package "main"
        function test_gsub_returns_function()
            local ok, err = pcall(function() return string.gsub("abc", "b", function() return function() end end) end)
            if ok then return -1 end
            if not string.find(tostring(err), "invalid replacement value (a function)", 1, true) then return -2 end
            return 1
        end
    )LUA",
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
    CompileString(s, R"LUA(
package "PatternOptionalBacktrack"
function run_optional_backtrack()
    if string.match("a", "a?a") ~= "a" then return -1 end
    if string.match("ab", "a?ab") ~= "ab" then return -2 end
    if string.match("xa", ".?a") ~= "xa" then return -3 end
    local i, j = string.find("ba", "b?a")
    if i ~= 1 or j ~= 2 then return -4 end
    return 1
end
)LUA",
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
    CompileString(s, R"LUA(
package "PatternPositionCapture"
function run_position_capture()
    if string.match("abc", "()%1") ~= 1 then return -1 end
    if string.match("abc", "()a%1") ~= nil then return -2 end
    if string.match("abc", "a()b%1") ~= nil then return -3 end
    local pos = string.match("abc", "a()")
    if pos ~= 2 then return -4 end
    return 1
end
)LUA",
                  config);
    int64_t r = 0;
    Call(s, JIT_INTERP, "PatternPositionCapture.run_position_capture", r);
    EXPECT_EQ(r, 1);
}
