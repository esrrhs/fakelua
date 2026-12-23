#include <gtest/gtest.h>

#include "fakelua.h"
#include "jit/vm.h"
#include "test_jit.h"

using namespace fakelua;

TEST(test_math, test_math_basic) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./math/test_math_basic.lua", config);
        double res1 = 0;
        Call(s, jit_type, "test_math_basic", res1);
        EXPECT_NEAR(res1, 157.14159265358979, 1e-4);
    }

    FakeluaDeleteState(s);
}

TEST(test_math, test_math_trig) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./math/test_math_trig.lua", config);
        double res2 = 0.0;
        Call(s, jit_type, "test_math_trig", res2);
        EXPECT_NEAR(res2, 184.14159265358979, 1e-4);
    }

    FakeluaDeleteState(s);
}

TEST(test_math, test_math_exp_log) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./math/test_math_exp_log.lua", config);
        double res = 0.0;
        Call(s, jit_type, "test_math_exp_log", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_math, test_math_utils) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./math/test_math_utils.lua", config);
        double res = 0.0;
        Call(s, jit_type, "test_math_utils", res);
        EXPECT_NEAR(res, 33.5, 1e-4);
    }

    FakeluaDeleteState(s);
}

TEST(test_math, test_math_constants) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./math/test_math_constants.lua", config);
        int64_t res = 0;
        Call(s, jit_type, "test_math_constants", res);
        EXPECT_EQ(res, 100);
    }

    FakeluaDeleteState(s);
}

TEST(test_math, test_math_deg_rad) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./math/test_math_deg_rad.lua", config);
        int64_t res = 0;
        Call(s, jit_type, "test_math_deg_rad", res);
        EXPECT_EQ(res, 200);
    }

    FakeluaDeleteState(s);
}

TEST(test_math, test_math_random) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./math/test_math_random.lua", config);
        int64_t res = 0;
        Call(s, jit_type, "test_math_random", res);
        EXPECT_EQ(res, 300);
    }

    FakeluaDeleteState(s);
}

TEST(test_math, test_math_random_reverse_interval) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    CompileFile(s, "./math/test_math_random.lua", config);
    // TCC 是 C 编译器，不支持 C++ 异常传播，只测试 GCC 后端
    // math.random(100, 50) 应抛 "interval is empty"
    double res = 0;
    CallThrow(s, "test_math_random_reverse_interval", res);

    FakeluaDeleteState(s);
}

TEST(test_math, test_math_modf_frexp) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./math/test_math_modf_frexp.lua", config);
        int64_t res = 0;
        Call(s, jit_type, "test_math_modf_frexp", res);
        EXPECT_EQ(res, 400);
    }

    FakeluaDeleteState(s);
}

TEST(test_math, test_math_atan2) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./math/test_math_atan2.lua", config);
        double res = 0;
        Call(s, jit_type, "test_math_atan2", res);
        EXPECT_NEAR(res, 6000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_math, test_math_copysign) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./math/test_math_copysign.lua", config);
        double res = 0;
        Call(s, jit_type, "test_math_copysign", res);
        EXPECT_NEAR(res, 7000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_math, test_math_tointeger_bad_arg) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    CompileFile(s, "./math/test_math_tointeger_bad_arg.lua", config);

    // TCC 是 C 编译器，不支持 C++ 异常传播，只测试 GCC 后端
    double res = 0;
    CallThrow(s, "test_math_tointeger_bad_arg", res);

    FakeluaDeleteState(s);
}

TEST(test_math, test_math_tointeger_bad_arg_table) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    CompileFile(s, "./math/test_math_tointeger_bad_arg_table.lua", config);

    // TCC 是 C 编译器，不支持 C++ 异常传播，只测试 GCC 后端
    double res = 0;
    CallThrow(s, "test_math_tointeger_bad_tbl", res);

    FakeluaDeleteState(s);
}

TEST(test_math, test_math_abs_bad_arg) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    CompileFile(s, "./math/test_math_abs_bad_arg.lua", config);

    // TCC 是 C 编译器，不支持 C++ 异常传播，只测试 GCC 后端
    double res = 0;
    CallThrow(s, "test_math_abs_bad_arg", res);

    FakeluaDeleteState(s);
}

TEST(test_math, test_math_abs_bad_arg_table) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    CompileFile(s, "./math/test_math_abs_bad_arg_table.lua", config);

    // TCC 是 C 编译器，不支持 C++ 异常传播，只测试 GCC 后端
    double res = 0;
    CallThrow(s, "test_math_abs_bad_tbl", res);

    FakeluaDeleteState(s);
}

TEST(test_math, test_math_jit_guard) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    CompileFile(s, "./math/test_math_jit_guard.lua", config);

    double res = 0;
    CallThrow(s, "test_math_sqrt_bad_arg", res);
    CallThrow(s, "test_math_sin_bad_arg", res);
    CallThrow(s, "test_math_fmod_bad_arg", res);
    CallThrow(s, "test_math_randomseed_bad_table", res);
    CallThrow(s, "test_math_modf_bad_arg", res);
    CallThrow(s, "test_math_sqrt_bad_string", res);
    CallThrow(s, "test_math_randomseed_out_of_range", res);
    CallThrow(s, "test_math_randomseed_fractional", res);

    FakeluaDeleteState(s);
}

TEST(test_math, test_math_randomseed_nan) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    CompileFile(s, "./math/test_math_jit_guard.lua", config);
    double res = 0;
    CallThrow(s, "test_math_randomseed_nan", res);
    CallThrow(s, "test_math_randomseed_2pow63", res);

    FakeluaDeleteState(s);
}

TEST(test_math, test_math_abs) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./math/test_math_abs.lua", config);
        double res = 0;
        Call(s, jit_type, "test_math_abs", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_math, test_math_floor_ceil) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./math/test_math_floor_ceil.lua", config);
        double res = 0;
        Call(s, jit_type, "test_math_floor_ceil", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_math, test_math_sqrt) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./math/test_math_sqrt.lua", config);
        double res = 0;
        Call(s, jit_type, "test_math_sqrt", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_math, test_math_trig_full) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./math/test_math_trig_full.lua", config);
        double res = 0;
        Call(s, jit_type, "test_math_trig_full", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_math, test_math_sinh_cosh_tanh) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./math/test_math_sinh_cosh_tanh.lua", config);
        double res = 0;
        Call(s, jit_type, "test_math_sinh_cosh_tanh", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_math, test_math_fmod_ldexp) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./math/test_math_fmod_ldexp.lua", config);
        double res = 0;
        Call(s, jit_type, "test_math_fmod_ldexp", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_math, test_math_ult_ldexp_int) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./math/test_math_ult_ldexp_int.lua", config);
        double res = 0;
        Call(s, jit_type, "test_math_ult_ldexp_int", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_math, test_math_ult_2pow63) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    CompileFile(s, "./math/test_math_ult_ldexp_int.lua", config);
    double res = 0;
    CallThrow(s, "test_math_ult_2pow63", res);
    CallThrow(s, "test_math_ult_frac", res);
    CallThrow(s, "test_math_ldexp_2pow63", res);

    FakeluaDeleteState(s);
}

TEST(test_math, test_math_type_tointeger) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./math/test_math_type_tointeger.lua", config);
        double res = 0;
        Call(s, jit_type, "test_math_type_tointeger", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_math, test_math_max_min) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./math/test_math_max_min.lua", config);
        double res = 0;
        Call(s, jit_type, "test_math_max_min", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_math, test_math_max_min_precision) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    CompileFile(s, "./math/test_math_max_min_precision.lua", config);
    for (auto jit_type: AllJitTypes()) {
        SCOPED_TRACE(::testing::Message() << "jit=" << JitTypeName(jit_type));
        int64_t res = 0;
        Call(s, jit_type, "test_math_max_min_precision", res);
        EXPECT_EQ(res, 5000);
        Call(s, jit_type, "test_math_other_edge_cases", res);
        EXPECT_EQ(res, 5000);
    }
    int64_t res = 0;
    CallThrow(s, "test_math_max_invalid_string", res);
    CallThrow(s, "test_math_min_invalid_string", res);

    FakeluaDeleteState(s);
}

TEST(test_math, test_math_constants_full) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./math/test_math_constants_full.lua", config);
        double res = 0;
        Call(s, jit_type, "test_math_constants_full", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_math, test_math_log_with_base) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./math/test_math_log_atan.lua", config);
        double res = 0;
        Call(s, jit_type, "test_math_log_with_base", res);
        EXPECT_NEAR(res, 5000, 0.5);

        res = 0;
        Call(s, jit_type, "test_math_atan_two_args", res);
        EXPECT_NEAR(res, 5000, 0.5);

        res = 0;
        Call(s, jit_type, "test_math_modf_int", res);
        EXPECT_NEAR(res, 5000, 0.5);

        res = 0;
        Call(s, jit_type, "test_math_random_range", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_math, test_math_type_nil) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./math/test_math_type_nil.lua", config);
        int64_t res = 0;
        Call(s, jit_type, "test_math_type_nil", res);
        EXPECT_EQ(res, 5000);
    }

    FakeluaDeleteState(s);
}

TEST(test_math, test_math_fmod_zero) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./math/test_math_fmod_zero.lua", config);
        int64_t res = 0;
        Call(s, jit_type, "test_math_fmod_zero", res);
        EXPECT_EQ(res, 5000);
    }

    FakeluaDeleteState(s);
}

TEST(test_math, test_math_lua54_types) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        SCOPED_TRACE(::testing::Message() << "jit=" << JitTypeName(jit_type));
        CompileFile(s, "./math/test_math_lua54_types.lua", config);
        int64_t res = 0;
        Call(s, jit_type, "test_math_lua54_types", res);
        EXPECT_EQ(res, 5000);
    }

    FakeluaDeleteState(s);
}

TEST(test_math, test_math_boundary_nan_inf) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./math/test_math_boundary_nan_inf.lua", config);
        int64_t res = 0;
        Call(s, jit_type, "test_math_boundary_nan_inf", res);
        EXPECT_EQ(res, 5000);
    }

    FakeluaDeleteState(s);
}

TEST(test_math, test_math_boundary_integer) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./math/test_math_boundary_integer.lua", config);
        int64_t res = 0;
        Call(s, jit_type, "test_math_boundary_integer", res);
        EXPECT_EQ(res, 5000);
    }

    FakeluaDeleteState(s);
}

TEST(test_math, test_math_boundary_error) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    CompileFile(s, "./math/test_math_boundary_error.lua", config);

    // TCC 是 C 编译器，不支持 C++ 异常传播，只测试 GCC 后端
    double res = 0;
    CallThrow(s, "test_math_random_bad_arg", res);
    CallThrow(s, "test_math_randomseed_bad_arg", res);

    FakeluaDeleteState(s);
}

TEST(test_math, test_math_critical_boundary) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    // TCC 是 C 编译器，不支持 C++ 异常传播和某些表操作，只测试 GCC 后端
    CompileFile(s, "./math/test_math_critical_boundary.lua", config);
    int64_t res = 0;
    CallAll(s, "test_math_critical_boundary", res);
    EXPECT_EQ(res, 9999);

    FakeluaDeleteState(s);
}

TEST(test_math, test_math_int64_min_arith) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./math/test_math_int64_min_arith.lua", config);
        int64_t res = 0;
        Call(s, jit_type, "test_math_int64_min_arith", res);
        EXPECT_EQ(res, 100);
    }

    FakeluaDeleteState(s);
}

TEST(test_math, test_float_2pow63) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./math/test_float_2pow63.lua", config);
        int64_t res = 0;
        Call(s, jit_type, "test_float_2pow63", res);
        EXPECT_EQ(res, 100);
    }

    FakeluaDeleteState(s);
}

TEST(test_math, test_for_int64_overflow) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./math/test_for_int64_overflow.lua", config);
        int64_t res = 0;
        Call(s, jit_type, "test_for_int64_overflow", res);
        EXPECT_EQ(res, 100);
    }

    FakeluaDeleteState(s);
}

TEST(test_math, test_string_sub_overflow) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    CompileFile(s, "./math/test_math_critical_boundary.lua", config);
    // 超大 float index 应抛 "number has no integer representation"
    double res = 0;
    CallThrow(s, "test_string_sub_overflow", res);

    FakeluaDeleteState(s);
}

TEST(test_math, test_string_byte_overflow) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    CompileFile(s, "./math/test_math_critical_boundary.lua", config);
    double res = 0;
    CallThrow(s, "test_string_byte_overflow", res);

    FakeluaDeleteState(s);
}

TEST(test_math, test_math_random_neg) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    CompileFile(s, "./math/test_math_critical_boundary.lua", config);
    double res = 0;
    // math.random(-5) 应抛 "interval is empty"
    CallThrow(s, "test_math_random_neg", res);

    FakeluaDeleteState(s);
}

TEST(test_math, test_math_random_reverse) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    CompileFile(s, "./math/test_math_critical_boundary.lua", config);
    double res = 0;
    // math.random(5,3) 应抛 "interval is empty"
    CallThrow(s, "test_math_random_reverse", res);

    FakeluaDeleteState(s);
}

TEST(test_math, test_math_random_2pow63) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    CompileFile(s, "./math/test_math_critical_boundary.lua", config);
    double res = 0;
    CallThrow(s, "test_math_random_2pow63", res);

    FakeluaDeleteState(s);
}

TEST(test_math, test_string_method_colon) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    // 验证 string 库方法 colon 调用不 crash（Bug #1: FlGetTableStrId on string）
    CompileFile(s, "./math/test_math_critical_boundary.lua", config);
    int64_t res = 0;
    CallAll(s, "test_string_method_colon", res);
    EXPECT_EQ(res, 0);

    FakeluaDeleteState(s);
}

TEST(test_math, test_err_match) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    // 验证 err:match 不 crash（Bug #1: FlGetTableStrId on string in method call）
    CompileFile(s, "./math/test_math_critical_boundary.lua", config);
    int64_t res = 0;
    CallAll(s, "test_err_match", res);
    EXPECT_EQ(res, 0);

    FakeluaDeleteState(s);
}

// Math unified tests (GCC backend for coverage)
TEST(test_math, unified_abs_various) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_unified.lua", config);
    int64_t ret = 0;
    CallAll(s, "MathUnified.test_math_abs_various", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_math, unified_floor_ceil_various) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_unified.lua", config);
    int64_t ret = 0;
    CallAll(s, "MathUnified.test_math_floor_ceil_various", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_math, unified_sqrt_various) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_unified.lua", config);
    int64_t ret = 0;
    CallAll(s, "MathUnified.test_math_sqrt_various", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_math, unified_pow_various) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_unified.lua", config);
    int64_t ret = 0;
    CallAll(s, "MathUnified.test_math_pow_various", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_math, unified_trig_various) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_unified.lua", config);
    int64_t ret = 0;
    CallAll(s, "MathUnified.test_math_trig_various", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_math, unified_asin_acos) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_unified.lua", config);
    int64_t ret = 0;
    CallAll(s, "MathUnified.test_math_asin_acos", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_math, unified_atan_various) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_unified.lua", config);
    int64_t ret = 0;
    CallAll(s, "MathUnified.test_math_atan_various", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_math, unified_exp_log_various) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_unified.lua", config);
    int64_t ret = 0;
    CallAll(s, "MathUnified.test_math_exp_log_various", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_math, unified_hyperbolic) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_unified.lua", config);
    int64_t ret = 0;
    CallAll(s, "MathUnified.test_math_hyperbolic", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_math, unified_fmod_various) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_unified.lua", config);
    int64_t ret = 0;
    CallAll(s, "MathUnified.test_math_fmod_various", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_math, unified_ldexp_various) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_unified.lua", config);
    int64_t ret = 0;
    CallAll(s, "MathUnified.test_math_ldexp_various", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_math, unified_deg_rad_various) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_unified.lua", config);
    int64_t ret = 0;
    CallAll(s, "MathUnified.test_math_deg_rad_various", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_math, unified_copysign_various) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_unified.lua", config);
    int64_t ret = 0;
    CallAll(s, "MathUnified.test_math_copysign_various", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_math, unified_modf_various) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_unified.lua", config);
    int64_t ret = 0;
    CallAll(s, "MathUnified.test_math_modf_various", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_math, unified_frexp_various) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_unified.lua", config);
    int64_t ret = 0;
    CallAll(s, "MathUnified.test_math_frexp_various", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_math, unified_type_various) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_unified.lua", config);
    int64_t ret = 0;
    CallAll(s, "MathUnified.test_math_type_various", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_math, unified_tointeger_various) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_unified.lua", config);
    int64_t ret = 0;
    CallAll(s, "MathUnified.test_math_tointeger_various", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_math, unified_ult_various) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_unified.lua", config);
    int64_t ret = 0;
    CallAll(s, "MathUnified.test_math_ult_various", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_math, unified_max_min_various) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_unified.lua", config);
    int64_t ret = 0;
    CallAll(s, "MathUnified.test_math_max_min_various", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_math, unified_random_various) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_unified.lua", config);
    int64_t ret = 0;
    CallAll(s, "MathUnified.test_math_random_various", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_math, unified_random_m) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_unified.lua", config);
    int64_t ret = 0;
    CallAll(s, "MathUnified.test_math_random_m", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_math, unified_random_m_n) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_unified.lua", config);
    int64_t ret = 0;
    CallAll(s, "MathUnified.test_math_random_m_n", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_math, unified_randomseed_various) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_unified.lua", config);
    int64_t ret = 0;
    CallAll(s, "MathUnified.test_math_randomseed_various", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

// Math edge case tests
TEST(test_math, math_random_zero) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_edge.lua", config);
    int64_t ret = 0;
    CallAll(s, "MathTest.test_math_random_zero", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_math, math_randomseed_with_arg) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_edge.lua", config);
    int64_t ret = 0;
    CallAll(s, "MathTest.test_math_randomseed_with_arg", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_math, math_randomseed_no_arg) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_edge.lua", config);
    int64_t ret = 0;
    CallAll(s, "MathTest.test_math_randomseed_no_arg", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_math, math_random_int_arg) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_edge.lua", config);
    int64_t ret = 0;
    CallAll(s, "MathTest.test_math_random_int_arg", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_math, math_random_int_args) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_edge.lua", config);
    int64_t ret = 0;
    CallAll(s, "MathTest.test_math_random_int_args", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_math, math_random_negative) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_edge.lua", config);
    int64_t ret = 0;
    CallAll(s, "MathTest.test_math_random_negative", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_math, math_random_reverse) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_edge.lua", config);
    int64_t ret = 0;
    CallAll(s, "MathTest.test_math_random_reverse", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_math, math_abs_int64_min) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_edge.lua", config);
    int64_t ret = 0;
    CallAll(s, "MathTest.test_math_abs_int64_min", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_math, math_modf_negative) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_edge.lua", config);
    int64_t ret = 0;
    CallAll(s, "MathTest.test_math_modf_negative", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_math, math_frexp_negative) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_edge.lua", config);
    int64_t ret = 0;
    CallAll(s, "MathTest.test_math_frexp_negative", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_math, math_frexp_zero) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_edge.lua", config);
    int64_t ret = 0;
    CallAll(s, "MathTest.test_math_frexp_zero", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_math, math_type_various) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_edge.lua", config);
    int64_t ret = 0;
    CallAll(s, "MathTest.test_math_type_various", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_math, math_tointeger_various) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_edge.lua", config);
    int64_t ret = 0;
    CallAll(s, "MathTest.test_math_tointeger_various", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_math, math_ult_unsigned) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_edge.lua", config);
    int64_t ret = 0;
    CallAll(s, "MathTest.test_math_ult_unsigned", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_math, math_deg_various) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_edge.lua", config);
    int64_t ret = 0;
    CallAll(s, "MathTest.test_math_deg_various", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_math, math_rad_various) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_edge.lua", config);
    int64_t ret = 0;
    CallAll(s, "MathTest.test_math_rad_various", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_math, math_copysign_various) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_edge.lua", config);
    int64_t ret = 0;
    CallAll(s, "MathTest.test_math_copysign_various", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_math, math_log_with_base) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_edge.lua", config);
    int64_t ret = 0;
    CallAll(s, "MathTest.test_math_log_with_base", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_math, math_atan_two_args) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_edge.lua", config);
    int64_t ret = 0;
    CallAll(s, "MathTest.test_math_atan_two_args", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_math, math_max_string) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_edge.lua", config);
    int64_t ret = 0;
    CallAll(s, "MathTest.test_math_max_string", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_math, math_floor_ceil_int) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_edge.lua", config);
    int64_t ret = 0;
    CallAll(s, "MathTest.test_math_floor_ceil_int", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

// Random branches and additional coverage tests
// Normal tests use TCC backend, exception tests use GCC backend (TCC doesn't support C++ exception propagation)
TEST(test_math, random_branches) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_random_branches.lua", config);
    int64_t ret = 0;
    // Normal tests use TCC
    CallAll(s, "MathRandomBranches.test_random_single_arg", ret);
    EXPECT_EQ(ret, 1);
    ret = 0;
    CallAll(s, "MathRandomBranches.test_random_two_args", ret);
    EXPECT_EQ(ret, 1);
    ret = 0;
    CallAll(s, "MathRandomBranches.test_random_zero", ret);
    EXPECT_EQ(ret, 1);
    ret = 0;
    CallAll(s, "MathRandomBranches.test_random_same_bounds", ret);
    EXPECT_EQ(ret, 1);
    ret = 0;
    CallAll(s, "MathRandomBranches.test_random_large_range", ret);
    EXPECT_EQ(ret, 1);
    ret = 0;
    CallAll(s, "MathRandomBranches.test_random_full_uint64", ret);
    EXPECT_EQ(ret, 1);
    ret = 0;
    // Exception tests use GCC (TCC doesn't support C++ exception propagation)
    CallThrow(s, "MathRandomBranches.test_random_negative_interval", ret);
    ret = 0;
    CallThrow(s, "MathRandomBranches.test_random_empty_interval", ret);
    ret = 0;
    CallThrow(s, "MathRandomBranches.test_random_bad_type", ret);
    ret = 0;
    CallThrow(s, "MathRandomBranches.test_random_two_args_bad_type", ret);
    FakeluaDeleteState(s);
}

TEST(test_math, modf_frexp) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_random_branches.lua", config);
    int64_t ret = 0;
    // All normal tests use TCC
    CallAll(s, "MathRandomBranches.test_modf_float", ret);
    EXPECT_EQ(ret, 1);
    ret = 0;
    CallAll(s, "MathRandomBranches.test_modf_negative", ret);
    EXPECT_EQ(ret, 1);
    ret = 0;
    CallAll(s, "MathRandomBranches.test_modf_integer", ret);
    EXPECT_EQ(ret, 1);
    ret = 0;
    CallAll(s, "MathRandomBranches.test_modf_zero", ret);
    EXPECT_EQ(ret, 1);
    ret = 0;
    CallAll(s, "MathRandomBranches.test_frexp_positive", ret);
    EXPECT_EQ(ret, 1);
    ret = 0;
    CallAll(s, "MathRandomBranches.test_frexp_one", ret);
    EXPECT_EQ(ret, 1);
    ret = 0;
    CallAll(s, "MathRandomBranches.test_frexp_zero", ret);
    EXPECT_EQ(ret, 1);
    ret = 0;
    CallAll(s, "MathRandomBranches.test_frexp_fraction", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_math, pow_trig_coverage) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_random_branches.lua", config);
    int64_t ret = 0;
    // All normal tests use TCC
    CallAll(s, "MathRandomBranches.test_pow_basic", ret);
    EXPECT_EQ(ret, 1);
    ret = 0;
    CallAll(s, "MathRandomBranches.test_pow_negative_exp", ret);
    EXPECT_EQ(ret, 1);
    ret = 0;
    CallAll(s, "MathRandomBranches.test_pow_zero_exp", ret);
    EXPECT_EQ(ret, 1);
    ret = 0;
    CallAll(s, "MathRandomBranches.test_tan", ret);
    EXPECT_EQ(ret, 1);
    ret = 0;
    CallAll(s, "MathRandomBranches.test_tan_pi_over_4", ret);
    EXPECT_EQ(ret, 1);
    ret = 0;
    CallAll(s, "MathRandomBranches.test_exp", ret);
    EXPECT_EQ(ret, 1);
    ret = 0;
    CallAll(s, "MathRandomBranches.test_log10", ret);
    EXPECT_EQ(ret, 1);
    ret = 0;
    CallAll(s, "MathRandomBranches.test_log10_one", ret);
    EXPECT_EQ(ret, 1);
    ret = 0;
    CallAll(s, "MathRandomBranches.test_sinh", ret);
    EXPECT_EQ(ret, 1);
    ret = 0;
    CallAll(s, "MathRandomBranches.test_cosh", ret);
    EXPECT_EQ(ret, 1);
    ret = 0;
    CallAll(s, "MathRandomBranches.test_tanh", ret);
    EXPECT_EQ(ret, 1);
    ret = 0;
    CallAll(s, "MathRandomBranches.test_deg", ret);
    EXPECT_EQ(ret, 1);
    ret = 0;
    CallAll(s, "MathRandomBranches.test_rad", ret);
    EXPECT_EQ(ret, 1);
    ret = 0;
    CallAll(s, "MathRandomBranches.test_sqrt_edge", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_math, special_functions) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./math/test_math_special.lua", config);
    int64_t ret = 0;
    CallAll(s, "test_math_special", ret);
    EXPECT_EQ(ret, 1);
    int64_t throw_ret = 0;
    CallThrow(s, "test_math_clamp_bad_bounds", throw_ret);
    FakeluaDeleteState(s);
}

TEST(test_math, cov_math_inline_extra) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./math/test_math_inline_extra.lua", config);
        double res = 0;
        Call(s, jit_type, "test_math_inline_extra", res);
        EXPECT_EQ(res, 0.0) << "jit=" << JitTypeName(jit_type);
    }
    FakeluaDeleteState(s);
}

TEST(test_math, integer_for_clamps_finite_and_infinite_float_limits) {
    FakeluaStateGuard state;
    CompileFile(state.GetState(), "./math/test_for_int64_overflow.lua", {});
    for (auto backend: AllJitTypes()) {
        SCOPED_TRACE(JitTypeName(backend));
        int64_t result = 0;
        Call(state.GetState(), backend, "test_for_clamped_float_limits", result);
        EXPECT_EQ(result, 1);
    }
}

TEST(test_math, native_extrema_coerce_numeric_strings_and_compare_fractional_values) {
    FakeluaStateGuard state;
    auto *s = state.GetState();
    auto extrema = [&](const char *name, CVar first, CVar second) {
        CVar args[] = {first, second};
        return inter::CVarToNumber(CallByNameArgs(s, JIT_INTERP, name, 2, args));
    };
    EXPECT_DOUBLE_EQ(extrema("math.max", inter::NativeToFakeluaString(s, "1"), inter::NativeToFakeluaString(s, "2")), 2);
    EXPECT_DOUBLE_EQ(extrema("math.max", inter::NativeToFakeluaString(s, "1.25"), inter::NativeToFakeluaString(s, "2.5")), 2.5);
    EXPECT_DOUBLE_EQ(extrema("math.min", inter::NativeToFakeluaString(s, "1"), inter::NativeToFakeluaString(s, "2")), 1);
    EXPECT_DOUBLE_EQ(extrema("math.min", inter::NativeToFakeluaString(s, "1.25"), inter::NativeToFakeluaString(s, "2.5")), 1.25);
    EXPECT_DOUBLE_EQ(extrema("math.max", inter::NativeToFakeluaInt(s, 1), inter::NativeToFakeluaDouble(s, 1.5)), 1.5);
    EXPECT_DOUBLE_EQ(extrema("math.max", inter::NativeToFakeluaInt(s, 2), inter::NativeToFakeluaDouble(s, 1.5)), 2);
    EXPECT_DOUBLE_EQ(extrema("math.min", inter::NativeToFakeluaDouble(s, 1.0), inter::NativeToFakeluaInt(s, 1)), 1);
    CVar bounds[] = {inter::NativeToFakeluaInt(s, 1), inter::NativeToFakeluaInt(s, 2), inter::NativeToFakeluaInt(s, 0)};
    EXPECT_THROW(CallByNameArgs(s, JIT_INTERP, "math.clamp", 3, bounds), std::exception);
}

TEST(test_math, clamp_rejects_float_bounds_in_reverse_order) {
    FakeluaStateGuard state;
    CompileString(state.GetState(), R"LUA(
        package "main"
        function test_clamp_float_bounds()
            if math.clamp(1.5, 0.5, 2.5) ~= 1.5 then return -1 end
            if pcall(function() return math.clamp(1.5, 2.5, 0.5) end) then return -2 end
            if pcall(function() return math.clamp(1, 2.5, 2) end) then return -3 end
            if math.clamp(3.5, 0.5, 2.5) ~= 2.5 then return -4 end
            return 1
        end
    )LUA",
                  {});
    int64_t result = 0;
    CallAll(state.GetState(), "test_clamp_float_bounds", result);
    EXPECT_EQ(result, 1);
}
