#include "compile/compiler.h"
#include "fakelua.h"
#include "var/var.h"
#include "test_jit.h"
#include "var/var_string.h"
#include "gtest/gtest.h"

using namespace fakelua;

static void InferRunHelper(const std::function<void(State *, JITType, bool)> &f) {
    const auto s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    for (const auto type: AllJitTypes()) {
        f(s, type, true);
        f(s, type, false);
    }
    FakeluaDeleteState(s);
}

// Every math-specialized function is emitted together with a dynamic
// deoptimization variant named `<fn>__dyn` (compiled with full CVar dynamics).
// Shape assertions target the specialized/regular variants ("no IsTrue",
// "no CVar local"), while the __dyn body legitimately contains that dynamic
// machinery; strip the whole __dyn definition before scanning. Forward
// declarations (lines ending with ';') are kept.  Top-level function closing
// braces start at column 0 in generated code.
static std::string StripDynVariantBodies(const std::string &code) {
    std::string out;
    size_t pos = 0;
    while (pos < code.size()) {
        const size_t line_end = code.find('\n', pos);
        const size_t stop = (line_end == std::string::npos) ? code.size() : line_end;
        const std::string line = code.substr(pos, stop - pos);
        if (line.find("__dyn(VarClosure") != std::string::npos && line.find('{') != std::string::npos) {
            size_t p = (line_end == std::string::npos) ? code.size() : line_end + 1;
            while (p < code.size()) {
                const size_t e = code.find('\n', p);
                const size_t estop = (e == std::string::npos) ? code.size() : e;
                const std::string body_line = code.substr(p, estop - p);
                const size_t first = body_line.find_first_not_of(" \t");
                p = (e == std::string::npos) ? code.size() : e + 1;
                if (first == 0 && !body_line.empty() && body_line[0] == '}') {
                    break;
                }
            }
            pos = p;
            continue;
        }
        out += line;
        out.push_back('\n');
        pos = (line_end == std::string::npos) ? code.size() : line_end + 1;
    }
    return out;
}

// Compile a Lua file with record_c_code=true (both JIT backends disabled so the
// step is cheap) and return the recorded globals+decls+impls portion.  The
// returned string is also printed to stdout so that CI logs show the actual C
// output for every infer test case.
//
// By default the emitted <fn>__dyn deoptimization bodies are stripped: shape
// assertions almost always target the specialized/regular variants, while the
// fully-dynamic __dyn bodies legitimately contain IsTrue/CVar locals etc.
// Pass keep_dyn_variants=true when asserting on the deopt machinery itself.
static std::string InferGetCCode(const std::string &lua_file, bool keep_dyn_variants = false) {
    const auto s = FakeluaNewState();
    EXPECT_NE(s, nullptr);
    CompileConfig cfg;
    cfg.debug_mode = false;
    cfg.record_c_code = true;
    DisableAllJit(cfg);
    CompileFile(s, lua_file, cfg);
    const auto raw_code = GetLastRecordedCCode(s);
    FakeluaDeleteState(s);
    // Print so CI logs can be inspected even without a debugger.
    std::cout << "\n=== C code for " << lua_file << " ===\n" << raw_code << "=== end ===\n";
    return keep_dyn_variants ? raw_code : StripDynVariantBodies(raw_code);
}

// Full inference success: all ints, constant for-loop bounds give T_INT loop var.
// sum(1..10) = 55; i and sum must stay T_INT throughout.
TEST(infer, test_infer_typed_int_for) {
    const auto code = InferGetCCode("./infer/test_infer_typed_int_for.lua");
    // Both the accumulator and the loop variable must be declared as int64_t.
    ASSERT_NE(code.find("int64_t sum = 0;"), std::string::npos);
    ASSERT_NE(code.find("int64_t i = flua_for_ctrl_"), std::string::npos);
    // Native integer addition wraps via FL_INT_ADD — no OpAdd macro.
    ASSERT_NE(code.find("sum = (int64_t)((uint64_t)(sum) + (uint64_t)(i));"), std::string::npos);
    // No dynamic (CVar) accumulator declaration.
    ASSERT_EQ(code.find("CVar sum"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_typed_int_for.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 55);
    });
}

// Full inference success: float literal propagates as T_FLOAT through addition.
TEST(infer, test_infer_typed_float_local) {
    const auto code = InferGetCCode("./infer/test_infer_typed_float_local.lua");
    // Both locals must be typed as double.
    ASSERT_NE(code.find("double x = 1.0;"), std::string::npos);
    ASSERT_NE(code.find("double y = ((x) + (0.5));"), std::string::npos);
    // No CVar declarations for x or y.
    ASSERT_EQ(code.find("CVar x"), std::string::npos);
    ASSERT_EQ(code.find("CVar y"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_typed_float_local.lua", {.debug_mode = debug_mode});
        double ret = 0;
        Call(s, type, "test", ret);
        ASSERT_NEAR(ret, 1.5, 0.001);
    });
}

// Full inference success: INT + FLOAT promotes the result to T_FLOAT.
TEST(infer, test_infer_int_float_promotion) {
    const auto code = InferGetCCode("./infer/test_infer_int_float_promotion.lua");
    // a is T_INT, b is T_FLOAT (promoted from int + float literal).
    ASSERT_NE(code.find("int64_t a = 3;"), std::string::npos);
    ASSERT_NE(code.find("double b = ((a) + (1.5));"), std::string::npos);
    ASSERT_EQ(code.find("CVar a"), std::string::npos);
    ASSERT_EQ(code.find("CVar b"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_int_float_promotion.lua", {.debug_mode = debug_mode});
        double ret = 0;
        Call(s, type, "test", ret);
        ASSERT_NEAR(ret, 4.5, 0.001);
    });
}

// Mid-way degradation: a function-call result is T_DYNAMIC, so the binop
// and the local variable degrade to T_DYNAMIC and use CVar arithmetic.
TEST(infer, test_infer_degrade_func_call) {
    const auto code = InferGetCCode("./infer/test_infer_degrade_func_call.lua");
    // x must be CVar (helper() is T_DYNAMIC).
    ASSERT_NE(code.find("CVar x = "), std::string::npos);
    // Dynamic arithmetic macro must be used.
    // C++ CGen materializes operands into flua_inl_a_* temps; the selfhost compiler inlines the
    // dynamic add instead and falls back to FlOpAdd for non-numeric operands.
    ASSERT_TRUE(code.find("flua_inl_a_") != std::string::npos || code.find("FlOpAdd(") != std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_degrade_func_call.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 3);
    });
}

// Regression (issue #36): a method call on a call result (`make():get(k)`)
// inside a parameterised function used to SIGSEGV during math-parameter
// discovery. It must now compile, and still evaluate like the two-step form.
// Lua 夹具用了 container.map，container 模块关闭（minimal）时跳过。
#if FAKELUA_WITH_CONTAINER
TEST(infer, test_infer_method_call_on_call) {
    const auto code = InferGetCCode("./infer/test_infer_method_call_on_call.lua");
    ASSERT_NE(code.find("FlCallClosure"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_method_call_on_call.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 1);
        ASSERT_EQ(ret, 43);
        Call(s, type, "test_arith", ret, 2);
        ASSERT_EQ(ret, 85);
        Call(s, type, "test_var", ret, 3);
        ASSERT_EQ(ret, 45);
    });
}
#endif

// Mid-way degradation: a parameter-bound for loop. n is a math param.
// int 特化：sum/i 都是 int64_t。float 特化：Lua 5.4 仍走整数 for（FlForLimitToInt），
// sum 不会退化成 double。
TEST(infer, test_infer_degrade_param) {
    const auto code = InferGetCCode("./infer/test_infer_degrade_param.lua");
    // With snapshot-based specialization n becomes a math param (int64_t / double).
    // int specialization: sum and i are fully typed as int64_t.
    ASSERT_NE(code.find("int64_t sum = 0"), std::string::npos);
    ASSERT_NE(code.find("int64_t i = "), std::string::npos);
    // Lua 5.4：init/step 是整数时即使用 float 上限也走整数 for（FlForLimitToInt）。
    ASSERT_NE(code.find("FlForLimitToInt("), std::string::npos);
    ASSERT_EQ(code.find("double sum = 0"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_degrade_param.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 10);
        ASSERT_EQ(ret, 55);
    });
}

// Stable inference: reassigning an int variable with another int expression
// keeps MergeType(T_INT, T_INT) == T_INT; the declaration stays int64_t.
TEST(infer, test_infer_reassign_stable) {
    const auto code = InferGetCCode("./infer/test_infer_reassign_stable.lua");
    // x must stay int64_t throughout.
    ASSERT_NE(code.find("int64_t x = 1;"), std::string::npos);
    ASSERT_NE(code.find("x = (int64_t)((uint64_t)(x) + (uint64_t)(2));"), std::string::npos);
    ASSERT_EQ(code.find("CVar x"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_reassign_stable.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 3);
    });
}

// ForLoop with explicit integer step: begin=1, end=9, step=2 are all T_INT,
// so the loop variable stays T_INT and the typed int64_t for-loop path is used.
// Exercises the  !ExpStep() || ExpStep()->EvalType() == T_INT  branch.
TEST(infer, test_infer_for_step_int) {
    const auto code = InferGetCCode("./infer/test_infer_for_step_int.lua");
    // Typed int64_t for-loop path.
    ASSERT_NE(code.find("int64_t sum = 0;"), std::string::npos);
    ASSERT_NE(code.find("int64_t i = flua_for_ctrl_"), std::string::npos);
    ASSERT_EQ(code.find("int64_t flua_for_step_"), std::string::npos);
    ASSERT_EQ(code.find("CVar sum"), std::string::npos);
    ASSERT_EQ(code.find("CVar i"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_for_step_int.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 25);// 1+3+5+7+9
    });
}

// ForLoop with a math param step: snapshot-based specialization generates two
// specializations.
// int specialization: all loop vars are int64_t, sum is int64_t.
// float specialization: loop ctrl vars become double, sum degrades to CVar because
// MergeType(T_INT, T_FLOAT) = T_DYNAMIC.
TEST(infer, test_infer_for_step_dynamic) {
    const auto code = InferGetCCode("./infer/test_infer_for_step_dynamic.lua");
    // int specialization: all typed.
    ASSERT_NE(code.find("int64_t sum = 0"), std::string::npos);
    ASSERT_NE(code.find("int64_t i = "), std::string::npos);
    // float specialization: loop ctrl vars become double, sum becomes double.
    ASSERT_NE(code.find("double sum = 0"), std::string::npos);
    ASSERT_NE(code.find("double i = "), std::string::npos);
    ASSERT_NE(code.find("double flua_for_ctrl_"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_for_step_dynamic.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 2);
        ASSERT_EQ(ret, 25);// 1+3+5+7+9 with step=2
    });
}

// MergeType(T_INT, T_FLOAT) = T_DYNAMIC: x starts T_INT then is reassigned a
// float literal, which hits the different-non-unknown-types branch and degrades
// x to T_DYNAMIC.  The post-pass updates the declaration.
TEST(infer, test_infer_reassign_int_to_float) {
    const auto code = InferGetCCode("./infer/test_infer_reassign_int_to_float.lua");
    // x becomes double because int→float merges to float.
    ASSERT_NE(code.find("double x = 1;"), std::string::npos);
    ASSERT_EQ(code.find("CVar x = "), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_reassign_int_to_float.lua", {.debug_mode = debug_mode});
        double ret = 0;
        Call(s, type, "test", ret);
        ASSERT_NEAR(ret, 1.5, 0.001);
    });
}

// If body processed with new_scope=true: the assignment x = n inside the if block
// calls env_.Update, which walks outer scopes and may degrade x depending on the
// specialization bitmask.
// After comparison-based math-param detection, n > 0 causes n to be identified as a
// math param.  With numeric specialization:
// - test_0(int64_t n): x = n keeps x as T_INT (MergeType(T_INT,T_INT)=T_INT) → int64_t x
// - test_1(double n): x = n makes x T_DYNAMIC (MergeType(T_INT,T_FLOAT)=T_DYNAMIC) → CVar x
// The if condition n > 0 uses TryCompileNativeBoolExpr → native C comparison in both specs.
TEST(infer, test_infer_if_scope_degrade) {
    const auto code = InferGetCCode("./infer/test_infer_if_scope_degrade.lua");
    // Both specializations must exist.
    ASSERT_NE(code.find("test_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("test_1(double n)"), std::string::npos);
    ASSERT_NE(code.find("CVar flua_fn_test(VarClosure *_CL, CVar n)"), std::string::npos);
    // In the int specialization (test_0), x = n with n=T_INT keeps x as T_INT.
    ASSERT_NE(code.find("int64_t x"), std::string::npos);
    // In the float specialization (test_1), MergeType(T_INT, T_FLOAT) = T_FLOAT
    // so x becomes double.
    ASSERT_NE(code.find("double x = 5"), std::string::npos);
    // Both specs must use native C comparison, not IsTrue.
    ASSERT_NE(code.find("(n) > (0)"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_if_scope_degrade.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 2);
        ASSERT_EQ(ret, 2);
        Call(s, type, "test", ret, 0);
        ASSERT_EQ(ret, 5);
    });
}

// While body processed with new_scope=true: the assignment x = n inside the while
// loop body degrades x across the scope boundary.
// With numeric specialization, n is now a typed math param:
// - test_0(int64_t n): x = n keeps x as T_INT → int64_t x (no degradation in int path)
// - test_1(double n): x = n makes x T_FLOAT, merged with T_INT initial → T_DYNAMIC → CVar x
TEST(infer, test_infer_while_scope_degrade) {
    const auto code = InferGetCCode("./infer/test_infer_while_scope_degrade.lua");
    // In the float specialization (test_1), x becomes double.
    ASSERT_NE(code.find("double x = 5"), std::string::npos);
    // In the int specialization (test_0), x is correctly int64_t because x = n is T_INT throughout.
    ASSERT_NE(code.find("int64_t x"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_while_scope_degrade.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 0);
        ASSERT_EQ(ret, 1);// loop ran: n=0→x=0, n=1→x=1, n=2 exits
        Call(s, type, "test", ret, 3);
        ASSERT_EQ(ret, 5);// loop skipped: x unchanged
    });
}

// Type pollution: a is initially T_INT but later mutated to "hello" (T_DYNAMIC).
// b = a + 5 captures a's current value (10) at declaration time; the compiler
// must still emit valid C even though a becomes a CVar.  b == 15.
TEST(infer, test_infer_type_pollution) {
    const auto code = InferGetCCode("./infer/test_infer_type_pollution.lua");
    // a is mutated to a string later, so it must be CVar.
    ASSERT_NE(code.find("CVar a = "), std::string::npos);
    // b = a + 5 is computed while a is still numeric; b stays T_INT.
    ASSERT_NE(code.find("int64_t b = "), std::string::npos);
    ASSERT_EQ(code.find("CVar b"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_type_pollution.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 15);
    });
}

// Bottom-up / mixed-type: pure numeric expression using *, - and // are all
// typed now: (10+20)*3.14-(50//2) → T_FLOAT.  dynamic_res uses unknown_func()
// which is T_DYNAMIC.  dynamic_res = 100 + unknown_func() * 2 = 110.
TEST(infer, test_infer_bottom_up) {
    const auto code = InferGetCCode("./infer/test_infer_bottom_up.lua");
    // math_res is now T_FLOAT (all arithmetic ops are typed).
    ASSERT_NE(code.find("double math_res = "), std::string::npos);
    ASSERT_EQ(code.find("CVar math_res"), std::string::npos);
    // dynamic_res must still be CVar (function call forces T_DYNAMIC).
    ASSERT_NE(code.find("CVar dynamic_res = "), std::string::npos);
    // Dynamic arithmetic macros must be used for dynamic_res.
    // C++ CGen materializes operands into flua_inl_a_* temps; the selfhost compiler inlines the
    // dynamic add instead and falls back to FlOpAdd for non-numeric operands.
    ASSERT_TRUE(code.find("flua_inl_a_") != std::string::npos || code.find("FlOpAdd(") != std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_bottom_up.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 110);
    });
}

// do...end shadowing: inner `local val = "inner"` uses the `local` keyword and
// therefore creates a brand-new variable scoped to the do...end block; it does
// NOT mutate the outer val = 100.  After the block res = val + 1 = 101.
TEST(infer, test_infer_shadowing) {
    const auto code = InferGetCCode("./infer/test_infer_shadowing.lua");
    // Outer val and res must be int64_t (int literal, never mutated).
    ASSERT_NE(code.find("int64_t val = 100;"), std::string::npos);
    ASSERT_NE(code.find("int64_t res = "), std::string::npos);
    // Inner val (inside do...end block) is a string → CVar. Shadowed decls get a distinct C name.
    ASSERT_TRUE(code.find("CVar val = ") != std::string::npos || code.find("CVar flua_s_val_") != std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_shadowing.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 101);
    });
}

// Cross-scope mutation: `state = "error"` (no local!) inside an if block deep
// inside a for loop mutates the outer state, degrading it from T_INT to
// T_DYNAMIC.  After the loop state holds the string "error".
TEST(infer, test_infer_mutation) {
    const auto code = InferGetCCode("./infer/test_infer_mutation.lua");
    // state must be CVar (mutated to a string inside the for loop).
    ASSERT_NE(code.find("CVar state = "), std::string::npos);
    // The for loop bounds are all int, so the loop variable stays int64_t.
    ASSERT_NE(code.find("int64_t i = flua_for_ctrl_"), std::string::npos);
    ASSERT_EQ(code.find("int64_t state"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_mutation.lua", {.debug_mode = debug_mode});
        std::string ret;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, "error");
    });
}

// Assign-to-CVar via stale T_INT EvalType: sum is initialised as T_INT but
// degraded to T_DYNAMIC by  sum = "done"  in an else branch that the
// single-pass walk sees AFTER recording EvalType = T_INT on the assign node
// for  sum = sum + i  in the then branch.  Without the fix CGen emits
// CVar sum = (int64_t expression)  -- a C type error.
// With the fix typed_native_vars_ is consulted instead of EvalType.
TEST(infer, test_infer_assign_degraded_var) {
    const auto code = InferGetCCode("./infer/test_infer_assign_degraded_var.lua");
    // sum must be CVar (degraded by the "done" assignment).
    ASSERT_NE(code.find("CVar sum = "), std::string::npos);
    // The assignment in the then-branch must use OpAdd (CVar arithmetic), NOT
    // the native  sum = ((sum) + (i))  form that would be a C type error.
    // C++ CGen materializes operands into flua_inl_a_* temps; the selfhost compiler inlines the
    // dynamic add instead and falls back to FlOpAdd for non-numeric operands.
    ASSERT_TRUE(code.find("flua_inl_a_") != std::string::npos || code.find("FlOpAdd(") != std::string::npos);
    ASSERT_EQ(code.find("int64_t sum"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_assign_degraded_var.lua", {.debug_mode = debug_mode});
        std::string ret;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, "done");
    });
}

// Return with stale T_INT EvalType: the return expression has EvalType = T_INT
// (set by the single-pass walk before a later T_DYNAMIC mutation appears in
// source), but the variable is declared as CVar.  In subsequent loop
// iterations where the variable already holds a string, the old code emitted
// return (CVar){VAR_INT, x.data_.i}  -- returning a garbage integer.
// With the fix CompileExp is always used so the CVar is returned directly.
TEST(infer, test_infer_return_stale_type) {
    const auto code = InferGetCCode("./infer/test_infer_return_stale_type.lua");
    // x must be CVar.
    ASSERT_NE(code.find("CVar x = "), std::string::npos);
    // The return statement must pass the CVar directly ("return x;"), NOT box it
    // with a VAR_INT wrapper which would silently corrupt a string payload.
    ASSERT_NE(code.find("__fl_frame_ret = x;"), std::string::npos);
    // No return statement that boxes with VAR_INT (checks for the pattern that
    // would be emitted if the stale-EvalType bug were present).
    ASSERT_EQ(code.find("return (CVar){.type_ = VAR_INT, .data_.i = (int64_t)(x)"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_return_stale_type.lua", {.debug_mode = debug_mode});
        std::string ret;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, "modified");
    });
}

// InferPrefixExp "exp" branch: (a + 2) is a PrefixExp of type "exp" inside an
// Exp of type "prefixexp".  InferPrefixExp delegates to InferNode on the inner
// expression, yielding T_INT + T_INT = T_INT, so b is specialised as int64_t.
TEST(infer, test_infer_paren_exp) {
    const auto code = InferGetCCode("./infer/test_infer_paren_exp.lua");
    // Both a and b must be int64_t.
    ASSERT_NE(code.find("int64_t a = 3;"), std::string::npos);
    ASSERT_NE(code.find("int64_t b = (int64_t)((uint64_t)(a) + (uint64_t)(2));"), std::string::npos);
    ASSERT_EQ(code.find("CVar a"), std::string::npos);
    ASSERT_EQ(code.find("CVar b"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_paren_exp.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 5);
    });
}

// For-loop cursor/outer local same name (case1): outer a degrades to CVar after
// loop while cursor a remains native int in loop body.
TEST(infer, test_infer_for_shadow_case1) {
    const auto code = InferGetCCode("./infer/test_infer_for_shadow_case1.lua");
    ASSERT_NE(code.find("CVar a = "), std::string::npos);// outer a
    ASSERT_NE(code.find("int64_t sum = 0;"), std::string::npos);
    ASSERT_TRUE(code.find("int64_t a = flua_for_ctrl_") != std::string::npos || code.find("int64_t flua_s_a_") != std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_for_shadow_case1.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 55);
    });
}

// For-loop cursor assigned string in body (case2): cursor must be CVar even
// when bounds are integer-specialized, and outer a remains independently mutable.
TEST(infer, test_infer_for_shadow_case2) {
    const auto code = InferGetCCode("./infer/test_infer_for_shadow_case2.lua");
    ASSERT_NE(code.find("CVar a = "), std::string::npos);
    ASSERT_EQ(code.find("int64_t a = flua_for_ctrl_"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_for_shadow_case2.lua", {.debug_mode = debug_mode});
        std::string ret;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, "test");
    });
}

// For-loop cursor/outer local same name (case3): outer numeric a must stay
// typed after loop and support native numeric assignment.
TEST(infer, test_infer_for_shadow_case3) {
    const auto code = InferGetCCode("./infer/test_infer_for_shadow_case3.lua");
    ASSERT_NE(code.find("int64_t a = 2;"), std::string::npos);// outer a
    ASSERT_TRUE(code.find("int64_t a = flua_for_ctrl_") != std::string::npos || code.find("int64_t flua_s_a_") != std::string::npos);
    ASSERT_NE(code.find("a = (int64_t)((uint64_t)(a) + (uint64_t)(1));"), std::string::npos);// outer post-loop assign

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_for_shadow_case3.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 3);
    });
}

// For-loop cursor assigned string in body (case4): inner cursor a is CVar while
// outer a remains int64_t and is still used natively after loop.
TEST(infer, test_infer_for_shadow_case4) {
    const auto code = InferGetCCode("./infer/test_infer_for_shadow_case4.lua");
    ASSERT_NE(code.find("int64_t a = 2;"), std::string::npos);// outer a
    ASSERT_TRUE(code.find("CVar a = (CVar){.type_ = VAR_INT, .data_.i = (int64_t)(flua_for_ctrl_") != std::string::npos ||
                code.find("CVar flua_s_a_") != std::string::npos);
    ASSERT_NE(code.find("a = (int64_t)((uint64_t)(a) + (uint64_t)(1));"), std::string::npos);// outer post-loop assign

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_for_shadow_case4.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 3);
    });
}

// Extra uncovered scenario: inner typed local `a` must not leak and pollute the
// outer dynamic `a` declaration/assignments after leaving do...end scope.
TEST(infer, test_infer_do_shadow_typed_over_dynamic) {
    const auto code = InferGetCCode("./infer/test_infer_do_shadow_typed_over_dynamic.lua");
    ASSERT_NE(code.find("CVar a = "), std::string::npos);// outer a
    ASSERT_TRUE(code.find("int64_t a = ") != std::string::npos || code.find("int64_t flua_s_a_") != std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_do_shadow_typed_over_dynamic.lua", {.debug_mode = debug_mode});
        std::string ret;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, "after");
    });
}

// INT - INT = INT specialization: x=10, x=x-3 stays T_INT.
TEST(infer, test_infer_typed_int_minus) {
    const auto code = InferGetCCode("./infer/test_infer_typed_int_minus.lua");
    ASSERT_NE(code.find("int64_t x = 10;"), std::string::npos);
    ASSERT_NE(code.find("x = (int64_t)((uint64_t)(x) - (uint64_t)(3));"), std::string::npos);
    ASSERT_EQ(code.find("CVar x"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_typed_int_minus.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 7);
    });
}

// INT * INT = INT specialization: x=3, y=x*4 stays T_INT.
TEST(infer, test_infer_typed_int_star) {
    const auto code = InferGetCCode("./infer/test_infer_typed_int_star.lua");
    ASSERT_NE(code.find("int64_t x = 3;"), std::string::npos);
    ASSERT_NE(code.find("int64_t y = (int64_t)((uint64_t)(x) * (uint64_t)(4));"), std::string::npos);
    ASSERT_EQ(code.find("CVar x"), std::string::npos);
    ASSERT_EQ(code.find("CVar y"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_typed_int_star.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 12);
    });
}

// INT - FLOAT promotes to T_FLOAT: x=3 (T_INT), y=x-1.5 → T_FLOAT.
TEST(infer, test_infer_typed_float_minus) {
    const auto code = InferGetCCode("./infer/test_infer_typed_float_minus.lua");
    ASSERT_NE(code.find("int64_t x = 3;"), std::string::npos);
    ASSERT_NE(code.find("double y = ((x) - (1.5));"), std::string::npos);
    ASSERT_EQ(code.find("CVar x"), std::string::npos);
    ASSERT_EQ(code.find("CVar y"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_typed_float_minus.lua", {.debug_mode = debug_mode});
        double ret = 0;
        Call(s, type, "test", ret);
        ASSERT_NEAR(ret, 1.5, 0.001);
    });
}

// FLOAT * INT promotes to T_FLOAT: x=2.5 (T_FLOAT), y=x*2 → T_FLOAT.
TEST(infer, test_infer_typed_float_star) {
    const auto code = InferGetCCode("./infer/test_infer_typed_float_star.lua");
    ASSERT_NE(code.find("double x = 2.5;"), std::string::npos);
    ASSERT_NE(code.find("double y = ((x) * (2));"), std::string::npos);
    ASSERT_EQ(code.find("CVar x"), std::string::npos);
    ASSERT_EQ(code.find("CVar y"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_typed_float_star.lua", {.debug_mode = debug_mode});
        double ret = 0;
        Call(s, type, "test", ret);
        ASSERT_NEAR(ret, 5.0, 0.001);
    });
}

// For-loop with STAR: sum = sum + i*2 uses PLUS and STAR, both T_INT.
// sum(2*(1..5)) = 30.
TEST(infer, test_infer_typed_int_for_star) {
    const auto code = InferGetCCode("./infer/test_infer_typed_int_for_star.lua");
    ASSERT_NE(code.find("int64_t sum = 0;"), std::string::npos);
    ASSERT_NE(code.find("int64_t i = flua_for_ctrl_"), std::string::npos);
    ASSERT_NE(code.find("sum = (int64_t)((uint64_t)(sum) + (uint64_t)((int64_t)((uint64_t)(i) * (uint64_t)(2))));"), std::string::npos);
    ASSERT_EQ(code.find("CVar sum"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_typed_int_for_star.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 30);
    });
}

// SLASH always produces T_FLOAT: 7/2 = 3.5.
TEST(infer, test_infer_typed_float_slash) {
    const auto code = InferGetCCode("./infer/test_infer_typed_float_slash.lua");
    ASSERT_NE(code.find("double x = "), std::string::npos);
    ASSERT_EQ(code.find("CVar x"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_typed_float_slash.lua", {.debug_mode = debug_mode});
        double ret = 0;
        Call(s, type, "test", ret);
        ASSERT_NEAR(ret, 3.5, 0.001);
    });
}

// POW always produces T_FLOAT: 2^10 = 1024.0.
TEST(infer, test_infer_typed_float_pow) {
    const auto code = InferGetCCode("./infer/test_infer_typed_float_pow.lua");
    ASSERT_NE(code.find("double x = "), std::string::npos);
    ASSERT_EQ(code.find("CVar x"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_typed_float_pow.lua", {.debug_mode = debug_mode});
        double ret = 0;
        Call(s, type, "test", ret);
        ASSERT_NEAR(ret, 1024.0, 0.001);
    });
}

// INT // INT = T_INT: 7//2 = 3 (floor division).
TEST(infer, test_infer_typed_int_double_slash) {
    const auto code = InferGetCCode("./infer/test_infer_typed_int_double_slash.lua");
    ASSERT_NE(code.find("int64_t x = "), std::string::npos);
    ASSERT_EQ(code.find("CVar x"), std::string::npos);
    // Must use the FlFloorDivInt helper.
    ASSERT_NE(code.find("FlFloorDivInt("), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_typed_int_double_slash.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 3);
    });
}

// INT % INT = T_INT: 7%3 = 1 (modulo).
TEST(infer, test_infer_typed_int_mod) {
    const auto code = InferGetCCode("./infer/test_infer_typed_int_mod.lua");
    ASSERT_NE(code.find("int64_t x = "), std::string::npos);
    ASSERT_EQ(code.find("CVar x"), std::string::npos);
    // Must use the FlModInt helper.
    // C++ CGen expands FlModInt inline (__fl_ma % __fl_mb); the selfhost compiler calls FlModInt.
    ASSERT_TRUE(code.find("__fl_ma % __fl_mb") != std::string::npos || code.find("FlModInt(") != std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_typed_int_mod.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 1);
    });
}

// FLOAT // INT = T_FLOAT: 7.0//2 = 3.0 (floor division with float).
TEST(infer, test_infer_typed_float_double_slash) {
    const auto code = InferGetCCode("./infer/test_infer_typed_float_double_slash.lua");
    ASSERT_NE(code.find("double x = "), std::string::npos);
    ASSERT_EQ(code.find("CVar x"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_typed_float_double_slash.lua", {.debug_mode = debug_mode});
        double ret = 0;
        Call(s, type, "test", ret);
        ASSERT_NEAR(ret, 3.0, 0.001);
    });
}

// FLOAT % INT = T_FLOAT: 7.5%2 = 1.5 (modulo with float).
TEST(infer, test_infer_typed_float_mod) {
    const auto code = InferGetCCode("./infer/test_infer_typed_float_mod.lua");
    ASSERT_NE(code.find("double x = "), std::string::npos);
    ASSERT_EQ(code.find("CVar x"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_typed_float_mod.lua", {.debug_mode = debug_mode});
        double ret = 0;
        Call(s, type, "test", ret);
        ASSERT_NEAR(ret, 1.5, 0.001);
    });
}

// Negative floor division with Lua semantics: -7//2 = -4 (NOT -3).
TEST(infer, test_infer_typed_int_negative_floor_div) {
    const auto code = InferGetCCode("./infer/test_infer_typed_int_negative_floor_div.lua");
    ASSERT_NE(code.find("int64_t x = "), std::string::npos);
    ASSERT_EQ(code.find("CVar x"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_typed_int_negative_floor_div.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, -4);
    });
}

// Negative modulo with Lua semantics: -7%2 = 1 (NOT -1).
TEST(infer, test_infer_typed_int_negative_mod) {
    const auto code = InferGetCCode("./infer/test_infer_typed_int_negative_mod.lua");
    ASSERT_NE(code.find("int64_t x = "), std::string::npos);
    ASSERT_EQ(code.find("CVar x"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_typed_int_negative_mod.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 1);
    });
}

// ===== Numeric Specialization Tests =====

// fib(n) has one math param (n).  The compiler must generate fib_0 (int) and
// fib_1 (double) specializations, and the recursive calls inside fib_0 must
// be direct calls to fib_0 (not back through the entry dispatcher).
TEST(infer, test_spec_fib) {
    const auto code = InferGetCCode("./infer/test_spec_fib.lua");
    // Entry dispatcher must exist (original CVar signature).
    ASSERT_NE(code.find("CVar flua_fn_fib(VarClosure *_CL, CVar n)"), std::string::npos);
    // Two specialization declarations — now return native types directly.
    ASSERT_NE(code.find("int64_t flua_fn_fib_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("double flua_fn_fib_1(double n)"), std::string::npos);
    // Dispatcher boxes the native result back into CVar.
    ASSERT_NE(code.find("fib_0(n.data_.i)"), std::string::npos);
    ASSERT_NE(code.find("fib_1(n.data_.f)"), std::string::npos);
    // Inside fib_0, recursive calls must go directly to fib_0 (not fib).
    ASSERT_NE(code.find("fib_0((int64_t)((uint64_t)(n) - (uint64_t)(1)))"), std::string::npos);
    ASSERT_NE(code.find("fib_0((int64_t)((uint64_t)(n) - (uint64_t)(2)))"), std::string::npos);
    // Inside fib_1, recursive calls must go directly to fib_1.
    ASSERT_NE(code.find("fib_1(((n) - (1)))"), std::string::npos);
    ASSERT_NE(code.find("fib_1(((n) - (2)))"), std::string::npos);
    // The entry dispatcher must NOT be called recursively from fib_0/fib_1.
    // Check: no FakeluaCallByName("fib") in the generated code.
    ASSERT_EQ(code.find("FakeluaCallByName(_S, kFlJitType, \"fib\""), std::string::npos);
    // Verify spec bodies use native add directly (no CVar wrapping of recursive results).
    ASSERT_NE(code.find("__fl_frame_ret = (int64_t)((uint64_t)(flua_native_"), std::string::npos);

    // Functional verification: fib(10) == 55.
    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_fib.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "fib", ret, 10);
        ASSERT_EQ(ret, 55);
    });
}

// test(a,b,c,d,e) has two math params: b (idx 1) and e (idx 4).
// The compiler must generate 4 specializations (b/e each int or float).
TEST(infer, test_spec_multi_param) {
    const auto code = InferGetCCode("./infer/test_spec_multi_param.lua");
    // All 4 specializations should be declared.
    ASSERT_NE(code.find("test_0_0"), std::string::npos);
    ASSERT_NE(code.find("test_1_0"), std::string::npos);
    ASSERT_NE(code.find("test_0_1"), std::string::npos);
    ASSERT_NE(code.find("test_1_1"), std::string::npos);
    // Entry function with CVar params.
    ASSERT_NE(code.find("CVar flua_fn_test(VarClosure *_CL, CVar a, CVar b, CVar c, CVar d, CVar e)"), std::string::npos);
    // int/int case: both b and e are int64_t in test_0_0.
    ASSERT_NE(code.find("test_0_0(CVar a, int64_t b"), std::string::npos);
    ASSERT_NE(code.find("test_1_1(CVar a, double b"), std::string::npos);

    // Functional verification: test(0, 3, 0, 0, 4) == 7.
    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_multi_param.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 0, 3, 0, 0, 4);
        ASSERT_EQ(ret, 7);
    });
}

// test(n): n is accessed through a local alias x = n, and x * x is the
// arithmetic expression.  The analyzer must trace n → x and mark n as a
// math param.
TEST(infer, test_spec_wrapper_var) {
    const auto code = InferGetCCode("./infer/test_spec_wrapper_var.lua");
    // Specializations must be generated.
    ASSERT_NE(code.find("test_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("test_1(double n)"), std::string::npos);
    // Entry dispatcher must check type.
    ASSERT_NE(code.find("CVar flua_fn_test(VarClosure *_CL, CVar n)"), std::string::npos);

    // Functional verification: test(5) == 25.
    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_wrapper_var.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5);
        ASSERT_EQ(ret, 25);
    });
}

// Optimization 1: bitwise operators propagate T_INT when both operands are T_INT

// INT & INT = T_INT: 10 & 3 = 2.
TEST(infer, test_infer_typed_int_bitand) {
    const auto code = InferGetCCode("./infer/test_infer_typed_int_bitand.lua");
    ASSERT_NE(code.find("int64_t x = 10;"), std::string::npos);
    ASSERT_NE(code.find("int64_t y = (((int64_t)(x)) & ((int64_t)(3)));"), std::string::npos);
    ASSERT_EQ(code.find("CVar x"), std::string::npos);
    ASSERT_EQ(code.find("CVar y"), std::string::npos);
    // Must NOT fall back to the dynamic OpBitAnd macro.
    ASSERT_EQ(code.find("OpBitAnd("), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_typed_int_bitand.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 2);// 10 & 3 = 2
    });
}

TEST(infer, test_infer_bitand_integer_repr_float) {
    const auto code = InferGetCCode("./infer/test_infer_bitand_integer_repr_float.lua");
    ASSERT_NE(code.find("test_1(double n)"), std::string::npos);
    ASSERT_NE(code.find("FlToIntChecked("), std::string::npos);
    ASSERT_NE(code.find("CVar flua_fn_test_err(VarClosure *_CL)"), std::string::npos);
    ASSERT_NE(code.find("test_1(1.5)"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_bitand_integer_repr_float.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 1.0);
        ASSERT_EQ(ret, 1);
    });
}

// INT | INT = T_INT: 12 | 3 = 15.
TEST(infer, test_infer_typed_int_bitor) {
    const auto code = InferGetCCode("./infer/test_infer_typed_int_bitor.lua");
    ASSERT_NE(code.find("int64_t x = 12;"), std::string::npos);
    ASSERT_NE(code.find("int64_t y = (((int64_t)(x)) | ((int64_t)(3)));"), std::string::npos);
    ASSERT_EQ(code.find("CVar x"), std::string::npos);
    ASSERT_EQ(code.find("CVar y"), std::string::npos);
    ASSERT_EQ(code.find("OpBitOr("), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_typed_int_bitor.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 15);// 12 | 3 = 15
    });
}

// INT ~ INT = T_INT (XOR): 5 ~ 3 = 6.
TEST(infer, test_infer_typed_int_bitxor) {
    const auto code = InferGetCCode("./infer/test_infer_typed_int_bitxor.lua");
    ASSERT_NE(code.find("int64_t x = 5;"), std::string::npos);
    ASSERT_NE(code.find("int64_t y = (((int64_t)(x)) ^ ((int64_t)(3)));"), std::string::npos);
    ASSERT_EQ(code.find("CVar x"), std::string::npos);
    ASSERT_EQ(code.find("CVar y"), std::string::npos);
    ASSERT_EQ(code.find("OpBitXor("), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_typed_int_bitxor.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 6);// 5 ^ 3 = 6
    });
}

// INT << INT = T_INT: 1 << 4 = 16.
TEST(infer, test_infer_typed_int_leftshift) {
    const auto code = InferGetCCode("./infer/test_infer_typed_int_leftshift.lua");
    ASSERT_NE(code.find("int64_t x = 1;"), std::string::npos);
    // CompileNumericExp now uses FlLShiftInt for Lua-correct clamping semantics.
    ASSERT_NE(code.find("FlLShiftInt(((int64_t)(x)), ((int64_t)(4)))"), std::string::npos);
    ASSERT_NE(code.find("int64_t y ="), std::string::npos);
    ASSERT_EQ(code.find("CVar x"), std::string::npos);
    ASSERT_EQ(code.find("CVar y"), std::string::npos);
    ASSERT_EQ(code.find("OpLeftShift("), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_typed_int_leftshift.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 16);// 1 << 4 = 16
    });
}

// INT >> INT = T_INT: 256 >> 3 = 32.
TEST(infer, test_infer_typed_int_rightshift) {
    const auto code = InferGetCCode("./infer/test_infer_typed_int_rightshift.lua");
    ASSERT_NE(code.find("int64_t x = 256;"), std::string::npos);
    // CompileNumericExp now uses FlRShiftInt for Lua-correct clamping semantics.
    ASSERT_NE(code.find("FlRShiftInt(((int64_t)(x)), ((int64_t)(3)))"), std::string::npos);
    ASSERT_NE(code.find("int64_t y ="), std::string::npos);
    ASSERT_EQ(code.find("CVar x"), std::string::npos);
    ASSERT_EQ(code.find("CVar y"), std::string::npos);
    ASSERT_EQ(code.find("OpRightShift("), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_typed_int_rightshift.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 32);// 256 >> 3 = 32
    });
}

// Optimization 2: unary operators propagate T_INT / T_FLOAT

// Unary minus on an integer variable yields T_INT → int64_t.
TEST(infer, test_infer_typed_int_unary_minus) {
    const auto code = InferGetCCode("./infer/test_infer_typed_int_unary_minus.lua");
    ASSERT_NE(code.find("int64_t n = 5;"), std::string::npos);
    ASSERT_NE(code.find("int64_t x = "), std::string::npos);
    // Lua 5.4：整数取负走无符号回绕，不能写成 C 的 `-(n)`（INT64_MIN 是 UB）。
    ASSERT_NE(code.find("(int64_t)(0ULL - (uint64_t)(n))"), std::string::npos);
    ASSERT_EQ(code.find("CVar x"), std::string::npos);
    ASSERT_EQ(code.find("OpUnaryMinus("), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_typed_int_unary_minus.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, -5);
    });
}

// Unary minus on a float variable yields T_FLOAT → double.
TEST(infer, test_infer_typed_float_unary_minus) {
    const auto code = InferGetCCode("./infer/test_infer_typed_float_unary_minus.lua");
    ASSERT_NE(code.find("double x = "), std::string::npos);
    ASSERT_NE(code.find("(-(n))"), std::string::npos);
    ASSERT_EQ(code.find("CVar x"), std::string::npos);
    ASSERT_EQ(code.find("OpUnaryMinus("), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_typed_float_unary_minus.lua", {.debug_mode = debug_mode});
        double ret = 0;
        Call(s, type, "test", ret);
        ASSERT_NEAR(ret, -3.14, 0.001);
    });
}

// Bitwise NOT on an integer literal yields T_INT → int64_t. ~7 = -8.
TEST(infer, test_infer_typed_int_bitnot) {
    const auto code = InferGetCCode("./infer/test_infer_typed_int_bitnot.lua");
    ASSERT_NE(code.find("int64_t x = "), std::string::npos);
    ASSERT_NE(code.find("(~((int64_t)(7)))"), std::string::npos);
    ASSERT_EQ(code.find("CVar x"), std::string::npos);
    ASSERT_EQ(code.find("OpBitNot("), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_typed_int_bitnot.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, -8);// ~7 == -8 in two's complement
    });
}

// Unary minus on integer variable for-loop bounds enables the T_INT fast path.
// bound = 5; for i = -bound, bound: sum = -5+...+5 = 0.
TEST(infer, test_infer_unary_minus_for_bound) {
    const auto code = InferGetCCode("./infer/test_infer_unary_minus_for_bound.lua");
    ASSERT_NE(code.find("int64_t bound = 5;"), std::string::npos);
    ASSERT_NE(code.find("int64_t sum = 0;"), std::string::npos);
    ASSERT_NE(code.find("int64_t flua_for_ctrl_"), std::string::npos);
    ASSERT_NE(code.find("int64_t i = flua_for_ctrl_"), std::string::npos);
    ASSERT_NE(code.find("(int64_t)(0ULL - (uint64_t)(bound))"), std::string::npos);
    ASSERT_EQ(code.find("CVar sum"), std::string::npos);
    ASSERT_EQ(code.find("CVar i"), std::string::npos);
    ASSERT_EQ(code.find("CVar flua_for_ctrl_"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_unary_minus_for_bound.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 0);// -5+...+5 = 0
    });
}

// Specialization: BITNOT (~) of a math param in arithmetic uses native fast path

// InferArgTypeForSpec handles BITNOT: when the operand is T_INT the result is
// T_INT, so (~n) + 1 uses the native C arithmetic path in the int specialization.
// For n=5: ~5 = -6 (int64_t bitwise NOT), -6 + 1 = -5.
TEST(infer, test_spec_bitnot_param) {
    const auto code = InferGetCCode("./infer/test_spec_bitnot_param.lua");
    // Both int and float specializations must be declared.
    ASSERT_NE(code.find("test_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("test_1(double n)"), std::string::npos);
    // The int specialization must use the native BITNOT form (not OpBitNot).
    // CompileNumericExp for BITNOT generates (~((int64_t)(n))).
    ASSERT_NE(code.find("(~((int64_t)(n)))"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_bitnot_param.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5);
        ASSERT_EQ(ret, -5);// ~5 = -6, -6 + 1 = -5
    });
}

// Optimization 3: T_FLOAT for-loop fast path (double control variables)

// All-float bounds: for i = 1.0, 3.0 → double fast path.
// sum = 1.0 + 2.0 + 3.0 = 6.0.
TEST(infer, test_infer_typed_float_for) {
    const auto code = InferGetCCode("./infer/test_infer_typed_float_for.lua");
    ASSERT_NE(code.find("double sum = "), std::string::npos);
    ASSERT_NE(code.find("double flua_for_ctrl_"), std::string::npos);
    ASSERT_NE(code.find("double i = flua_for_ctrl_"), std::string::npos);
    ASSERT_EQ(code.find("CVar sum"), std::string::npos);
    ASSERT_EQ(code.find("CVar i"), std::string::npos);
    // Must NOT use the CVar for-loop path (step_pos_var / cond_var).
    ASSERT_EQ(code.find("CVar flua_for_ctrl_"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_typed_float_for.lua", {.debug_mode = debug_mode});
        double ret = 0;
        Call(s, type, "test", ret);
        ASSERT_NEAR(ret, 6.0, 0.001);// 1.0+2.0+3.0
    });
}

// Float bounds with explicit float step: for i = 0.0, 1.0, 0.5.
// sum = 0.0 + 0.5 + 1.0 = 1.5.
TEST(infer, test_infer_typed_float_for_step) {
    const auto code = InferGetCCode("./infer/test_infer_typed_float_for_step.lua");
    ASSERT_NE(code.find("double sum = "), std::string::npos);
    ASSERT_NE(code.find("double flua_for_ctrl_"), std::string::npos);
    ASSERT_NE(code.find("double i = flua_for_ctrl_"), std::string::npos);
    ASSERT_EQ(code.find("CVar sum"), std::string::npos);
    ASSERT_EQ(code.find("CVar i"), std::string::npos);
    ASSERT_EQ(code.find("CVar flua_for_ctrl_"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_typed_float_for_step.lua", {.debug_mode = debug_mode});
        double ret = 0;
        Call(s, type, "test", ret);
        ASSERT_NEAR(ret, 1.5, 0.001);// 0.0+0.5+1.0
    });
}

// Mixed int/float bounds (begin=int, end=float): Lua 5.4 integer for + forlimit.
// sum = 1+2+3+4+5 = 15.
TEST(infer, test_infer_typed_float_for_mixed) {
    const auto code = InferGetCCode("./infer/test_infer_typed_float_for_mixed.lua");
    ASSERT_NE(code.find("int64_t flua_for_ctrl_"), std::string::npos);
    ASSERT_NE(code.find("int64_t i = flua_for_ctrl_"), std::string::npos);
    ASSERT_NE(code.find("FlForLimitToInt("), std::string::npos);
    ASSERT_EQ(code.find("CVar flua_for_ctrl_"), std::string::npos);
    ASSERT_EQ(code.find("CVar i = "), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_typed_float_for_mixed.lua", {.debug_mode = debug_mode});
        double ret = 0;
        Call(s, type, "test", ret);
        ASSERT_NEAR(ret, 15.0, 0.001);// 1+2+3+4+5
    });
}

// C 关键字函数的特化调用必须发出 sanitization 后的符号。
TEST(infer, test_spec_c_keyword) {
    const auto code = InferGetCCode("./jit/test_spec_c_keyword.lua");
    ASSERT_NE(code.find("flua_id_int_0("), std::string::npos);
    for (size_t p = 0; (p = code.find("int_0(", p)) != std::string::npos; p += 6) {
        ASSERT_GE(p, 8u);
        ASSERT_EQ(code.compare(p - 8, 8, "flua_id_"), 0);
    }

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_spec_c_keyword.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_spec_c_keyword", ret);
        ASSERT_EQ(ret, 7);
    });
}

TEST(infer, test_spec_field_merge_sanitize) {
    const auto code = InferGetCCode("./jit/test_spec_field_merge_sanitize.lua");
    ASSERT_NE(code.find("_s_a_b_1"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_spec_field_merge_sanitize.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_spec_field_merge_sanitize", ret, true);
        ASSERT_EQ(ret, 1);
        Call(s, type, "test_spec_field_merge_sanitize", ret, false);
        ASSERT_EQ(ret, 2);
    });
}

TEST(infer, test_infer_typed_int_for_neg_step_1) {
    const auto code = InferGetCCode("./infer/test_infer_typed_int_for_neg_step_1.lua");
    ASSERT_NE(code.find("int64_t sum = "), std::string::npos);
    ASSERT_NE(code.find("for (; flua_for_ctrl_"), std::string::npos);
    ASSERT_TRUE(code.find("FlForIntAdvance(") != std::string::npos || code.find("INT64_MIN") != std::string::npos || code.find("(-9223372036854775807LL - 1LL)") != std::string::npos);
    ASSERT_EQ(code.find("int64_t flua_for_step_"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_typed_int_for_neg_step_1.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 55);// sum of 10..1
    });
}

TEST(infer, test_infer_typed_int_for_neg_step_2) {
    const auto code = InferGetCCode("./infer/test_infer_typed_int_for_neg_step_2.lua");
    ASSERT_NE(code.find("int64_t sum = "), std::string::npos);
    ASSERT_NE(code.find("for (; flua_for_ctrl_"), std::string::npos);
    ASSERT_TRUE(code.find("FlForIntAdvance(") != std::string::npos || code.find("INT64_MIN") != std::string::npos || code.find("(-9223372036854775807LL - 1LL)") != std::string::npos);
    ASSERT_EQ(code.find("int64_t flua_for_step_"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_typed_int_for_neg_step_2.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 30);// 10 + 8 + 6 + 4 + 2
    });
}

TEST(infer, test_infer_typed_float_for_neg_step_1) {
    const auto code = InferGetCCode("./infer/test_infer_typed_float_for_neg_step_1.lua");
    ASSERT_NE(code.find("double sum = "), std::string::npos);
    ASSERT_NE(code.find("flua_for_started_"), std::string::npos);
    ASSERT_NE(code.find("--"), std::string::npos);
    ASSERT_EQ(code.find("double flua_for_step_"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_typed_float_for_neg_step_1.lua", {.debug_mode = debug_mode});
        double ret = 0;
        Call(s, type, "test", ret);
        ASSERT_NEAR(ret, 55.0, 0.001);// sum of 10.0..1.0
    });
}

TEST(infer, test_infer_typed_float_for_neg_step_2) {
    const auto code = InferGetCCode("./infer/test_infer_typed_float_for_neg_step_2.lua");
    ASSERT_NE(code.find("double sum = "), std::string::npos);
    ASSERT_NE(code.find("flua_for_started_"), std::string::npos);
    ASSERT_NE(code.find(" += -2"), std::string::npos);
    ASSERT_EQ(code.find("double flua_for_step_"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_typed_float_for_neg_step_2.lua", {.debug_mode = debug_mode});
        double ret = 0;
        Call(s, type, "test", ret);
        ASSERT_NEAR(ret, 30.0, 0.001);// 10.0 + 8.0 + 6.0 + 4.0 + 2.0
    });
}

// CollectReassignedVars must descend into elseif blocks (type_inferencer.cpp lines 553-555).
// n is a math param; the function body has an if/elseif structure.
TEST(infer, test_spec_elseif_param) {
    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_elseif_param.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 8);
        ASSERT_EQ(ret, 11);// n=8: r = 8+1=9, elseif branch: r = 9+2=11
    });
}

// CollectReassignedVars must descend into ForIn blocks (type_inferencer.cpp lines 574-578).
// n is a math param; the function body has a for-in loop that reassigns sum.
TEST(infer, test_spec_forin_param) {
    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_forin_param.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 10);
        ASSERT_EQ(ret, 16);// sum = 10+0 + 1+2+3 = 16
    });
}

TEST(infer, test_infer_forin_scope_injection) {
    const auto code = InferGetCCode("./infer/test_infer_forin_scope_injection.lua");
    ASSERT_NE(code.find("int64_t k = 100;"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_forin_scope_injection.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 112);
    });
}

// Optimization: reassigned math params are still specialized

// GCD-style: both a and b are reassigned inside the while loop body
// (a = tmp; b = a % b). The compiler must still mark them as math params
// and generate int/float specializations.
TEST(infer, test_spec_reassign_gcd) {
    const auto code = InferGetCCode("./infer/test_spec_reassign_gcd.lua");
    // With two math params the suffixes are _0_0, _1_0, _0_1, _1_1.
    ASSERT_NE(code.find("test_0_0(int64_t a, int64_t b)"), std::string::npos);
    ASSERT_NE(code.find("test_1_1(double a, double b)"), std::string::npos);
    // Entry dispatcher must check type and route.
    ASSERT_NE(code.find("CVar flua_fn_test(VarClosure *_CL, CVar a, CVar b)"), std::string::npos);
    // In the all-int specialization, the reassignment of b must use native int64_t modulo.
    // C++ CGen expands FlModInt inline (__fl_ma % __fl_mb); the selfhost compiler calls FlModInt.
    ASSERT_TRUE(code.find("__fl_ma % __fl_mb") != std::string::npos || code.find("FlModInt(") != std::string::npos);
    // In the all-int specialization, while condition b != 0 must be a direct C comparison.
    ASSERT_NE(code.find("(b) != (0)"), std::string::npos);
    // No dynamic IsTrue for the while condition in the int specialization.
    ASSERT_EQ(code.find("IsTrue"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_reassign_gcd.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 48, 18);
        ASSERT_EQ(ret, 6);
        Call(s, type, "test", ret, 100, 75);
        ASSERT_EQ(ret, 25);
        Call(s, type, "test", ret, 7, 13);
        ASSERT_EQ(ret, 1);
    });
}

// PowMod-style: base and exp are both reassigned inside the while loop body.
// The compiler must still specialize them as math params.
TEST(infer, test_spec_reassign_powmod) {
    const auto code = InferGetCCode("./infer/test_spec_reassign_powmod.lua");
    // With three math params the all-int suffix is _0_0_0.
    ASSERT_NE(code.find("test_0_0_0(int64_t base, int64_t exp, int64_t mod)"), std::string::npos);
    // Entry dispatcher must exist with CVar params.
    ASSERT_NE(code.find("CVar flua_fn_test(VarClosure *_CL, CVar base, CVar exp, CVar mod)"), std::string::npos);
    // In the int specialization, loop body arithmetic must use native int64_t.
    // C++ CGen expands FlModInt inline (__fl_ma % __fl_mb); the selfhost compiler calls FlModInt.
    ASSERT_TRUE(code.find("__fl_ma % __fl_mb") != std::string::npos || code.find("FlModInt(") != std::string::npos);
    ASSERT_NE(code.find("FlFloorDivInt("), std::string::npos);
    // The while condition in the int specialization must be a direct C comparison.
    ASSERT_NE(code.find("(exp) > (0)"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_reassign_powmod.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 2, 10, 1000);
        ASSERT_EQ(ret, 24);// 2^10 mod 1000 = 1024 mod 1000 = 24
        Call(s, type, "test", ret, 3, 5, 100);
        ASSERT_EQ(ret, 43);// 3^5 mod 100 = 243 mod 100 = 43
        Call(s, type, "test", ret, 7, 1, 1000000007);
        ASSERT_EQ(ret, 7);
    });
}

// Optimization: native C comparisons in if/while/repeat/elseif conditions

// if condition with T_INT operands: TryCompileNativeBoolExpr must emit
// if ((x) > (5)) directly, without IsTrue or a bool temp variable.
TEST(infer, test_native_bool_if) {
    const auto code = InferGetCCode("./infer/test_native_bool_if.lua");
    // int specialization: condition must be a direct C comparison.
    ASSERT_NE(code.find("((x) > (5))"), std::string::npos);
    // No dynamic IsTrue call for the if condition.
    ASSERT_EQ(code.find("IsTrue"), std::string::npos);
    // No flua_ibt_ temp bool variable.
    ASSERT_EQ(code.find("flua_ibt_"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_native_bool_if.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 10);
        ASSERT_EQ(ret, 1);
        Call(s, type, "test", ret, 3);
        ASSERT_EQ(ret, 0);
    });
}

// while condition with T_INT operands: TryCompileNativeBoolExpr must emit
// while ((x) > (0)) directly, without the fallback while(1)+IsTrue pattern.
TEST(infer, test_native_bool_while) {
    const auto code = InferGetCCode("./infer/test_native_bool_while.lua");
    // int specialization: direct C comparison in while.
    ASSERT_NE(code.find("while ((x) > (0))"), std::string::npos);
    // No IsTrue or flua_wbt_ temp bool variable for the while condition.
    ASSERT_EQ(code.find("flua_wbt_"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_native_bool_while.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5);
        ASSERT_EQ(ret, 15);// 5+4+3+2+1
        Call(s, type, "test", ret, 0);
        ASSERT_EQ(ret, 0);
        Call(s, type, "test", ret, 3);
        ASSERT_EQ(ret, 6);// 3+2+1
    });
}

// repeat..until condition with T_INT operands: TryCompileNativeBoolExpr must emit
// if ((i) > (...)) break; directly, without IsTrue or a bool temp variable.
TEST(infer, test_native_bool_repeat) {
    const auto code = InferGetCCode("./infer/test_native_bool_repeat.lua");
    // int specialization: direct C comparison as the repeat..until exit check.
    ASSERT_NE(code.find("(i) > ("), std::string::npos);
    // No IsTrue or flua_rbt_ temp bool variable for the repeat condition.
    ASSERT_EQ(code.find("flua_rbt_"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_native_bool_repeat.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5);
        ASSERT_EQ(ret, 15);// 1+2+3+4+5
        Call(s, type, "test", ret, 1);
        ASSERT_EQ(ret, 1);
        Call(s, type, "test", ret, 10);
        ASSERT_EQ(ret, 55);
    });
}

// elseif condition with T_INT operands: both the if and elseif conditions must
// use direct C comparisons (no IsTrue, no flua_ibt_ temp bools).
TEST(infer, test_native_bool_elseif) {
    const auto code = InferGetCCode("./infer/test_native_bool_elseif.lua");
    // Both the if and the elseif must produce native comparisons.
    ASSERT_NE(code.find("((x) < (0))"), std::string::npos);
    ASSERT_NE(code.find("((x) == (0))"), std::string::npos);
    // No IsTrue or temp bool variables for the conditions.
    ASSERT_EQ(code.find("IsTrue"), std::string::npos);
    ASSERT_EQ(code.find("flua_ibt_"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_native_bool_elseif.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, -3);
        ASSERT_EQ(ret, -1);
        Call(s, type, "test", ret, 0);
        ASSERT_EQ(ret, 0);
        Call(s, type, "test", ret, 7);
        ASSERT_EQ(ret, 1);
    });
}

// Float comparison in if: x is T_FLOAT (after n + 0.0) and the comparison
// x >= 0.0 must also produce a direct C comparison (not IsTrue).
TEST(infer, test_native_bool_float) {
    const auto code = InferGetCCode("./infer/test_native_bool_float.lua");
    // float specialization: direct C comparison with >= and float literal.
    ASSERT_NE(code.find("((x) >= (0.0)"), std::string::npos);
    // No IsTrue or flua_ibt_ for the if condition.
    ASSERT_EQ(code.find("flua_ibt_"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_native_bool_float.lua", {.debug_mode = debug_mode});
        int ret = 0;
        double x = 1.5;
        Call(s, type, "test", ret, x);
        ASSERT_EQ(ret, 1);
        x = -0.5;
        Call(s, type, "test", ret, x);
        ASSERT_EQ(ret, 0);
    });
}

// AND of two native comparisons in if: (x == 1) and (y > 0) 必须短路，走 CompileBinop。
TEST(infer, test_native_bool_and) {
    const auto code = InferGetCCode("./infer/test_native_bool_and.lua");
    ASSERT_NE(code.find("(x) == (1)"), std::string::npos);
    ASSERT_NE(code.find("(y) > (0)"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_native_bool_and.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 1, 5);
        ASSERT_EQ(ret, 1);
        Call(s, type, "test", ret, 1, 0);
        ASSERT_EQ(ret, 0);
        Call(s, type, "test", ret, 2, 5);
        ASSERT_EQ(ret, 0);
    });
}

// OR of two native comparisons in if: (x < 0) or (x > 10) 必须短路，走 CompileBinop。
TEST(infer, test_native_bool_or) {
    const auto code = InferGetCCode("./infer/test_native_bool_or.lua");
    ASSERT_NE(code.find("(x) < (0)"), std::string::npos);
    ASSERT_NE(code.find("(x) > (10)"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_native_bool_or.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, -1);
        ASSERT_EQ(ret, 1);
        Call(s, type, "test", ret, 11);
        ASSERT_EQ(ret, 1);
        Call(s, type, "test", ret, 5);
        ASSERT_EQ(ret, 0);
    });
}

// NOT of a native comparison in if: not (x > 5) must produce !(...)
// without IsTrue or temp bool variables.
TEST(infer, test_native_bool_not) {
    const auto code = InferGetCCode("./infer/test_native_bool_not.lua");
    // The negated comparison must appear in the generated code.
    ASSERT_NE(code.find("!(("), std::string::npos);
    ASSERT_NE(code.find("((x) > (5))"), std::string::npos);
    // No IsTrue or temp bool variables.
    ASSERT_EQ(code.find("IsTrue"), std::string::npos);
    ASSERT_EQ(code.find("flua_ibt_"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_native_bool_not.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 3);
        ASSERT_EQ(ret, 1);
        Call(s, type, "test", ret, 10);
        ASSERT_EQ(ret, 0);
    });
}

// Deeply nested AND chain: (x > 0) and (y > 0) and (z > 0) 必须短路，走 CompileBinop。
TEST(infer, test_native_bool_nested) {
    const auto code = InferGetCCode("./infer/test_native_bool_nested.lua");
    ASSERT_NE(code.find("(x) > (0)"), std::string::npos);
    ASSERT_NE(code.find("(y) > (0)"), std::string::npos);
    ASSERT_NE(code.find("(z) > (0)"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_native_bool_nested.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 1, 2, 3);
        ASSERT_EQ(ret, 1);
        Call(s, type, "test", ret, 1, 0, 3);
        ASSERT_EQ(ret, 0);
        Call(s, type, "test", ret, 0, 2, 3);
        ASSERT_EQ(ret, 0);
        Call(s, type, "test", ret, 1, 2, 0);
        ASSERT_EQ(ret, 0);
    });
}

// Missing grammar cases: LEFT_SHIFT/RIGHT_SHIFT and NUMBER_SIGN (#) in
// math param specialization context

// Math param n: n << 2 should use the native arithmetic fast path via
// kNativeArithOps + FlLShiftInt.  InferArgTypeForSpec already returns T_INT
// for LEFT_SHIFT; kNativeArithOps now includes LEFT_SHIFT.
// For n=5: 5 << 2 = 20.
TEST(infer, test_spec_leftshift_param) {
    const auto code = InferGetCCode("./infer/test_spec_leftshift_param.lua");
    // Both int and float specializations must be declared.
    ASSERT_NE(code.find("test_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("test_1(double n)"), std::string::npos);
    // The int specialization must use FlLShiftInt (not OpLeftShift).
    ASSERT_NE(code.find("FlLShiftInt("), std::string::npos);
    ASSERT_EQ(code.find("OpLeftShift("), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_leftshift_param.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5);
        ASSERT_EQ(ret, 20);// 5 << 2 = 20
    });
}

// Math param n: n >> 1 should use the native arithmetic fast path via
// kNativeArithOps + FlRShiftInt.  InferArgTypeForSpec already returns T_INT
// for RIGHT_SHIFT; kNativeArithOps now includes RIGHT_SHIFT.
// For n=16: 16 >> 1 = 8.
TEST(infer, test_spec_rightshift_param) {
    const auto code = InferGetCCode("./infer/test_spec_rightshift_param.lua");
    // Both int and float specializations must be declared.
    ASSERT_NE(code.find("test_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("test_1(double n)"), std::string::npos);
    // The int specialization must use FlRShiftInt (not OpRightShift).
    ASSERT_NE(code.find("FlRShiftInt("), std::string::npos);
    ASSERT_EQ(code.find("OpRightShift("), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_rightshift_param.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 16);
        ASSERT_EQ(ret, 8);// 16 >> 1 = 8
    });
}

// Math param n: n + #s should use the native arithmetic fast path because
// InferArgTypeForSpec now returns T_INT for unop NUMBER_SIGN (# always
// yields an integer), enabling CompileNumericExp to emit FlLenInt.
// For n=10 and s="hello" (length 5): test(10) == 15.
TEST(infer, test_spec_len_param) {
    const auto code = InferGetCCode("./infer/test_spec_len_param.lua");
    // Both int and float specializations must be declared.
    ASSERT_NE(code.find("test_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("test_1(double n)"), std::string::npos);
    // The int specialization must call FlLenInt to get the string length.
    ASSERT_NE(code.find("FlLenInt("), std::string::npos);
    // No dynamic OpLen call in the generated code.
    ASSERT_EQ(code.find("OpLen("), std::string::npos);
    // Fix: NUMBER_SIGN in EvalReturnExpType now returns T_INT, so n+#s yields
    // a T_INT return and the int specialization returns int64_t natively.
    ASSERT_NE(code.find("int64_t flua_fn_test_0(int64_t n)"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_len_param.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 10);
        ASSERT_EQ(ret, 15);// n=10, #"hello"=5, 10+5=15
    });
}

// Missing grammar cases: for-loop with math param as bound, and comparison
// with a specialized function call result.

// Math param n used as the upper bound of a numeric for-loop.
// TypeInferencer identifies n as a math param via the inner sum + i arithmetic
// (n=T_INT → bound T_INT → loop var i T_INT → T_INT + T_INT = T_INT; vs
// n=T_DYNAMIC → end T_DYNAMIC → i T_DYNAMIC → T_DYNAMIC).
// In the int specialization, CompileStmtForLoop must detect all bounds as T_INT
// (from the snapshot) and emit int64_t control variables.
// test(10) == 55, test(5) == 15.
TEST(infer, test_spec_for_bound_param) {
    const auto code = InferGetCCode("./infer/test_spec_for_bound_param.lua");
    // Both int and float specializations must be declared.
    ASSERT_NE(code.find("test_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("test_1(double n)"), std::string::npos);
    // Entry dispatcher must exist.
    ASSERT_NE(code.find("CVar flua_fn_test(VarClosure *_CL, CVar n)"), std::string::npos);
    // In the int specialization: native int64_t for-loop control variables.
    ASSERT_NE(code.find("int64_t flua_for_ctrl_"), std::string::npos);
    ASSERT_NE(code.find("int64_t i = flua_for_ctrl_"), std::string::npos);
    // The upper bound end variable is used (typed int path).
    ASSERT_NE(code.find("int64_t flua_for_end_"), std::string::npos);
    // No dynamic CVar control variables in the int specialization.
    ASSERT_EQ(code.find("CVar flua_for_ctrl_"), std::string::npos);
    ASSERT_EQ(code.find("CVar i"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_for_bound_param.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 10);
        ASSERT_EQ(ret, 55);// 1+2+...+10
        Call(s, type, "test", ret, 5);
        ASSERT_EQ(ret, 15);// 1+2+3+4+5
        Call(s, type, "test", ret, 0);
        ASSERT_EQ(ret, 0);// empty range
    });
}

// Comparison where the left operand is the result of a call to a specialized
// function f.  Without the TryCompileNativeBoolExpr fix, EvalType() would
// return T_DYNAMIC for f(n) (function calls are always T_DYNAMIC) and the
// condition would fall through to the IsTrue dynamic path.  With the fix,
// InferArgTypeForSpec(f(n)) returns T_INT in the int specialization, so the
// condition is emitted as a native C comparison.
// For n > 0: f(n) = 2n > n is true, return x (= n); for n = 0: return 0.
TEST(infer, test_spec_compare_func_result) {
    const auto code = InferGetCCode("./infer/test_spec_compare_func_result.lua");
    // Both f and test must be specialized and now return native int64_t directly.
    ASSERT_NE(code.find("int64_t flua_fn_f_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("int64_t flua_fn_test_0(int64_t n)"), std::string::npos);
    // The if condition must use a direct C comparison: f_0(n) is called natively.
    ASSERT_NE(code.find("f_0(n)"), std::string::npos);
    // With native returns, there is no .data_.i extraction for the spec call result.
    ASSERT_EQ(code.find("f_0(n).data_.i"), std::string::npos);
    // No dynamic IsTrue or flua_ibt_ temp bool variables.
    ASSERT_EQ(code.find("IsTrue"), std::string::npos);
    ASSERT_EQ(code.find("flua_ibt_"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_compare_func_result.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5);
        ASSERT_EQ(ret, 5);// f(5)=10 > 5 → true → return x=5
        Call(s, type, "test", ret, 0);
        ASSERT_EQ(ret, 0);// f(0)=0 > 0 → false → return 0
        Call(s, type, "test", ret, 3);
        ASSERT_EQ(ret, 3);// f(3)=6 > 3 → true → return x=3
    });
}

// Equality comparison (==) cannot drive math-param specialization because == works
// on any Lua type (strings, booleans, nil, tables). Specialising based on == alone
// would force callers to pass numeric values, breaking e.g. string equality calls.
// Here n is still specialised via arithmetic (n+1, n-1); m remains a CVar in
// specialised bodies, and the == condition uses OpEq + IsTrue.
TEST(infer, test_spec_compare_equal) {
    const auto code = InferGetCCode("./infer/test_spec_compare_equal.lua");
    ASSERT_NE(code.find("int64_t flua_fn_test_0(int64_t n, CVar m)"), std::string::npos);
    ASSERT_NE(code.find("double flua_fn_test_1(double n, CVar m)"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_compare_equal.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5, 5);
        ASSERT_EQ(ret, 6);
        Call(s, type, "test", ret, 5, 3);
        ASSERT_EQ(ret, 4);
        double dret = 0.0;
        Call(s, type, "test", dret, 2.5, 2.5);
        ASSERT_DOUBLE_EQ(dret, 3.5);
        Call(s, type, "test", dret, 2.5, 1.5);
        ASSERT_DOUBLE_EQ(dret, 1.5);
    });
}

// Pure equality comparison with no arithmetic: n and m are only compared via ==
// and returned as-is.  Because neither parameter participates in any arithmetic
// expression, HasArithmeticImprovement returns false and no numeric
// specialisation should be generated for test.  Only the generic CVar entry
// point must exist.  The function must also work correctly at runtime for
// integers, floats, and strings.
TEST(infer, test_spec_no_arith_compare_only) {
    const auto code = InferGetCCode("./infer/test_spec_no_arith_compare_only.lua");
    // No specialised variants must be emitted.
    ASSERT_EQ(code.find("test_0"), std::string::npos);
    ASSERT_EQ(code.find("test_1"), std::string::npos);
    // The generic CVar entry point must exist.
    ASSERT_NE(code.find("CVar flua_fn_test(VarClosure *_CL, CVar n, CVar m)"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_no_arith_compare_only.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5, 5);
        ASSERT_EQ(ret, 5);// n == m → return n
        Call(s, type, "test", ret, 5, 3);
        ASSERT_EQ(ret, 3);// n != m → return m
        double dret = 0.0;
        Call(s, type, "test", dret, 2.5, 2.5);
        ASSERT_DOUBLE_EQ(dret, 2.5);// n == m → return n
        Call(s, type, "test", dret, 2.5, 1.5);
        ASSERT_DOUBLE_EQ(dret, 1.5);// n != m → return m
        std::string sret;
        Call(s, type, "test", sret, std::string("hello"), std::string("hello"));
        ASSERT_EQ(sret, "hello");// string equality: return n
        Call(s, type, "test", sret, std::string("hello"), std::string("world"));
        ASSERT_EQ(sret, "world");// string inequality: return m
    });
}

// ParamAffectsArithmetic (degradation mode) must treat comparison operand type
// mismatches as degradation, not only compare-to-T_DYNAMIC.
// Here n changes from int (all_int, pinned) to float (without_n) via assignment,
// while m + 0 provides arithmetic improvement to enter specialization discovery.
TEST(infer, test_spec_compare_operand_int_float_degrade) {
    const auto code = InferGetCCode("./infer/test_spec_compare_operand_int_float_degrade.lua");
    // n and m must both be detected as math params.
    // n is reassigned to 1.5, so the int-entry clones take n via __fl_param_n into a double slot.
    ASSERT_NE(code.find("test_0_0(int64_t __fl_param_n, int64_t m)"), std::string::npos);
    ASSERT_NE(code.find("double n = (double)__fl_param_n;"), std::string::npos);
    ASSERT_NE(code.find("test_1_1(double n, double m)"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_compare_operand_int_float_degrade.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 3, 7);
        ASSERT_EQ(ret, 7);
        double dret = 0.0;
        Call(s, type, "test", dret, 3.0, 7.5);
        ASSERT_DOUBLE_EQ(dret, 7.5);
    });
}

// Missing grammar cases: pure unary ops as math params, and do...end blocks.

// Pure unary negation: function f(n) return -n end.
// Previously IsArithmeticBinop would skip this because there is no binary
// operator; n was not detected as a math param.
// With IsArithmeticExpr now handling unop MINUS, both specialisations are
// generated and the int spec returns int64_t natively.
// test(5) == -5, test(-3) == 3.
TEST(infer, test_spec_unary_minus_param) {
    const auto code = InferGetCCode("./infer/test_spec_unary_minus_param.lua");
    // Both int and float specializations must be declared.
    ASSERT_NE(code.find("test_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("test_1(double n)"), std::string::npos);
    // Specializations must use native negation (no OpUnaryMinus macro).
    ASSERT_NE(code.find("(-(n))"), std::string::npos);
    ASSERT_EQ(code.find("OpUnaryMinus("), std::string::npos);
    // Both specializations must return natively (int64_t / double).
    ASSERT_NE(code.find("int64_t flua_fn_test_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("double flua_fn_test_1(double n)"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_unary_minus_param.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5);
        ASSERT_EQ(ret, -5);
        Call(s, type, "test", ret, -3);
        ASSERT_EQ(ret, 3);
        double dret = 0.0;
        Call(s, type, "test", dret, 2.5);
        ASSERT_DOUBLE_EQ(dret, -2.5);
    });
}

// Pure bitwise NOT: function f(n) return ~n end.
// Like unary minus, previously no binary operator means n was not detected as
// a math param.  With the IsArithmeticExpr fix, both specialisations are
// generated.  Int spec uses native ~((int64_t)(n)) and returns int64_t.
// Float spec: ~T_FLOAT = T_DYNAMIC, so float spec returns CVar.
// test(5) == -6 (~5 = -6 in two's complement).
TEST(infer, test_spec_bitnot_standalone_param) {
    const auto code = InferGetCCode("./infer/test_spec_bitnot_standalone_param.lua");
    // Both int and float specializations must be declared.
    ASSERT_NE(code.find("test_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("test_1(double n)"), std::string::npos);
    // Int specialization: native BITNOT (~((int64_t)(n))).
    ASSERT_NE(code.find("(~((int64_t)(n)))"), std::string::npos);
    // Int specialization must return int64_t natively.
    ASSERT_NE(code.find("int64_t flua_fn_test_0(int64_t n)"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_bitnot_standalone_param.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5);
        ASSERT_EQ(ret, -6);// ~5 = -6
        Call(s, type, "test", ret, 0);
        ASSERT_EQ(ret, -1);// ~0 = -1
    });
}

// Return inside do...end block.
// Previously AllPathsReturn and CollectReturnExps did not recurse into
// SyntaxTreeType::Block (do...end) statements, so the return type was inferred
// as T_DYNAMIC (CVar) even when n+1 is clearly T_INT.
// With the fix, the int specialization returns int64_t natively.
// test(10) == 11.
TEST(infer, test_spec_do_return) {
    const auto code = InferGetCCode("./infer/test_spec_do_return.lua");
    // Both int and float specializations must be declared.
    ASSERT_NE(code.find("test_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("test_1(double n)"), std::string::npos);
    // Fix: return inside do...end is now detected, so int spec returns int64_t.
    ASSERT_NE(code.find("int64_t flua_fn_test_0(int64_t n)"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_do_return.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 10);
        ASSERT_EQ(ret, 11);
        Call(s, type, "test", ret, 0);
        ASSERT_EQ(ret, 1);
        double dret = 0.0;
        Call(s, type, "test", dret, 2.5);
        ASSERT_DOUBLE_EQ(dret, 3.5);
    });
}

// f uses n arithmetically (n+1) so it has a math param and gets specialised.
// But f always returns the string "hello", not a numeric result.
// InferArgTypeForSpec for f(n) must return T_DYNAMIC so the caller treats the
// CVar as opaque (no .data_.i access), and the returned string is preserved.
// This exercises the fixed-point return-type inference that was missing before.
TEST(infer, test_spec_non_numeric_return) {
    const auto code = InferGetCCode("./infer/test_spec_non_numeric_return.lua");
    // f must still be specialised (n is a math param due to n+1 arithmetic).
    ASSERT_NE(code.find("f_0(int64_t n)"), std::string::npos);
    // But since f returns a string, f_0 result must NOT be accessed via .data_.i
    // in test's body.  The call must go through the normal CVar path.
    ASSERT_EQ(code.find("f_0(n).data_.i"), std::string::npos);
    ASSERT_EQ(code.find("f_0(n).data_.f"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_non_numeric_return.lua", {.debug_mode = debug_mode});
        std::string ret;
        Call(s, type, "test", ret, 5);
        ASSERT_EQ(ret, "hello");
        Call(s, type, "test", ret, 0);
        ASSERT_EQ(ret, "hello");
    });
}

// Three-level nested call chain: func2 has direct arithmetic (n+1), func1
// only calls func2(n), and test only calls func1(n).  After the nested-call
// fix, HasMathCallImprovement propagates the math-param recognition upward:
// func1 and test are both specialised even though they contain no arithmetic
// operators themselves.  All three specialisations must return native int64_t
// so the whole call chain is free of CVar boxing/unboxing.
// test(10) == 11, test(2.5) == 3.5.
TEST(infer, test_spec_nested_call) {
    const auto code = InferGetCCode("./infer/test_spec_nested_call.lua");
    // All three functions must have an int64_t specialisation.
    ASSERT_NE(code.find("func2_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("func1_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("test_0(int64_t n)"), std::string::npos);
    // All three specialisations must return native int64_t (not CVar).
    ASSERT_NE(code.find("int64_t flua_fn_func2_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("int64_t flua_fn_func1_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("int64_t flua_fn_test_0(int64_t n)"), std::string::npos);
    // func1_0 must call func2_0 directly (native spec call, no boxing).
    ASSERT_NE(code.find("func2_0(n)"), std::string::npos);
    // test_0 must call func1_0 directly.
    ASSERT_NE(code.find("func1_0(n)"), std::string::npos);
    // CVar entry dispatchers must still exist for runtime polymorphism.
    ASSERT_NE(code.find("CVar flua_fn_func2(VarClosure *_CL, CVar n)"), std::string::npos);
    ASSERT_NE(code.find("CVar flua_fn_func1(VarClosure *_CL, CVar n)"), std::string::npos);
    ASSERT_NE(code.find("CVar flua_fn_test(VarClosure *_CL, CVar n)"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_nested_call.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 10);
        ASSERT_EQ(ret, 11);
        Call(s, type, "test", ret, 0);
        ASSERT_EQ(ret, 1);
        double dret = 0.0;
        Call(s, type, "test", dret, 2.5);
        ASSERT_DOUBLE_EQ(dret, 3.5);
    });
}

// args ::= (explist) | tableconstructor | LiteralString
// Ensure math-param specialisation analysis walks all function-call args forms
// without missing the normal explist-based specialisation path.
TEST(infer, test_spec_args_syntax_mix) {
    const auto code = InferGetCCode("./infer/test_spec_args_syntax_mix.lua");
    ASSERT_NE(code.find("int64_t flua_fn_callee_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("double flua_fn_callee_1(double n)"), std::string::npos);
    ASSERT_NE(code.find("int64_t flua_fn_test_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("double flua_fn_test_1(double n)"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_args_syntax_mix.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 10);
        ASSERT_EQ(ret, 11);
        double dret = 0.0;
        Call(s, type, "test", dret, 2.5);
        ASSERT_DOUBLE_EQ(dret, 3.5);
    });
}

TEST(infer, test_spec_local_from_func_call) {
    const auto code = InferGetCCode("./infer/test_spec_local_from_func_call.lua");
    // func must be specialised (has direct arithmetic n+1).
    ASSERT_NE(code.find("int64_t flua_fn_func_0(int64_t n)"), std::string::npos);
    // wrapper must also be specialised because it passes n to func's math param.
    ASSERT_NE(code.find("int64_t flua_fn_wrapper_0(int64_t n)"), std::string::npos);
    // local x should be declared as int64_t (not CVar) inside wrapper_0.
    ASSERT_NE(code.find("int64_t x ="), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_local_from_func_call.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "wrapper", ret, 10);
        ASSERT_EQ(ret, 11);
        double dret = 0.0;
        Call(s, type, "wrapper", dret, 2.5);
        ASSERT_DOUBLE_EQ(dret, 3.5);
    });
}

TEST(infer, test_spec_local_chain_from_func_call) {
    const auto code = InferGetCCode("./infer/test_spec_local_chain_from_func_call.lua");
    // func must be specialised (direct arithmetic n*2).
    ASSERT_NE(code.find("int64_t flua_fn_func_0(int64_t n)"), std::string::npos);
    // chain must also be specialised.
    ASSERT_NE(code.find("int64_t flua_fn_chain_0(int64_t n)"), std::string::npos);
    // Both x and y should be int64_t inside chain_0.
    ASSERT_NE(code.find("int64_t x ="), std::string::npos);
    ASSERT_NE(code.find("int64_t y ="), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_local_chain_from_func_call.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "chain", ret, 5);
        ASSERT_EQ(ret, 11);
        Call(s, type, "chain", ret, 3);
        ASSERT_EQ(ret, 7);
        double dret = 0.0;
        Call(s, type, "chain", dret, 2.5);
        ASSERT_DOUBLE_EQ(dret, 6.0);
    });
}

// Missing grammar cases: local function, for-loop with arithmetic bounds/step,
// break inside specialized loop, arithmetic local var chain, repeat...until.

// local function 形式的数学参数特化。
// square 通过 local function 定义，n 是数学参数（n*n 有算术改善）。
// DiscoverMathParams 对 LocalFunction 和 Function 均适用。
// test 通过嵌套调用推断也被特化（square(n)+1 触发改善）。
TEST(infer, test_spec_local_func) {
    const auto code = InferGetCCode("./infer/test_spec_local_func.lua");
    // local function square must be specialised.
    ASSERT_NE(code.find("int64_t flua_fn_square_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("double flua_fn_square_1(double n)"), std::string::npos);
    // Entry dispatcher must exist for square.
    ASSERT_NE(code.find("CVar flua_fn_square(VarClosure *_CL, CVar n)"), std::string::npos);
    // test must also be specialised via the nested-call improvement.
    ASSERT_NE(code.find("int64_t flua_fn_test_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("CVar flua_fn_test(VarClosure *_CL, CVar n)"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_local_func.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5);
        ASSERT_EQ(ret, 26);// 5*5+1
        Call(s, type, "test", ret, 3);
        ASSERT_EQ(ret, 10);// 3*3+1
        double dret = 0.0;
        Call(s, type, "test", dret, 2.0);
        ASSERT_DOUBLE_EQ(dret, 5.0);// 2.0*2.0+1
    });
}

// 数学参数 n 作为 for 循环上界的算术表达式（n * 2）。
// 整数特化中，ExpEnd = n*2 被快照标注为 T_INT，
// 使 CompileStmtForLoop 走 typed_int_for 路径，上界使用原生 int64_t 表达式。
TEST(infer, test_spec_for_arith_end) {
    const auto code = InferGetCCode("./infer/test_spec_for_arith_end.lua");
    // Both int and float specializations must be declared.
    ASSERT_NE(code.find("test_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("test_1(double n)"), std::string::npos);
    // In the int specialization: native int64_t for-loop control variables.
    ASSERT_NE(code.find("int64_t flua_for_ctrl_"), std::string::npos);
    ASSERT_NE(code.find("int64_t flua_for_end_"), std::string::npos);
    // No dynamic CVar control variables in the int specialization.
    ASSERT_EQ(code.find("CVar flua_for_ctrl_"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_for_arith_end.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5);
        ASSERT_EQ(ret, 55);// 1+2+...+10
        Call(s, type, "test", ret, 3);
        ASSERT_EQ(ret, 21);// 1+2+...+6
        Call(s, type, "test", ret, 0);
        ASSERT_EQ(ret, 0);// empty range
    });
}

// 数学参数 n 作为 for 循环步长的算术表达式（n + 1）。
// 整数特化中，ExpStep = n+1 被快照标注为 T_INT，
// 使 CompileStmtForLoop 走 typed_int_for 路径（begin/end/step 全为 T_INT）。
TEST(infer, test_spec_for_arith_step) {
    const auto code = InferGetCCode("./infer/test_spec_for_arith_step.lua");
    // Both int and float specializations must be declared.
    ASSERT_NE(code.find("test_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("test_1(double n)"), std::string::npos);
    // In the int specialization: native int64_t for-loop control variables.
    ASSERT_NE(code.find("int64_t flua_for_ctrl_"), std::string::npos);
    ASSERT_NE(code.find("int64_t flua_for_step_"), std::string::npos);
    ASSERT_NE(code.find("int64_t flua_for_end_"), std::string::npos);
    // No dynamic CVar control variables in the int specialization.
    ASSERT_EQ(code.find("CVar flua_for_ctrl_"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_for_arith_step.lua", {.debug_mode = debug_mode});
        int ret = 0;
        // step = n+1 = 3: i = 1, 4, 7, 10  -> sum = 22
        Call(s, type, "test", ret, 2);
        ASSERT_EQ(ret, 22);
        // step = n+1 = 4: i = 1, 5, 9  -> sum = 15
        Call(s, type, "test", ret, 3);
        ASSERT_EQ(ret, 15);
    });
}

// for 循环中 break 在数学参数特化函数里的正确性。
// n 为数学参数（sum + i 是整数算术），循环在 i > 3 时提前退出。
TEST(infer, test_spec_for_break) {
    const auto code = InferGetCCode("./infer/test_spec_for_break.lua");
    // Both int and float specializations must be declared.
    ASSERT_NE(code.find("test_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("test_1(double n)"), std::string::npos);
    // In the int specialization: native int64_t for-loop control variables.
    ASSERT_NE(code.find("int64_t flua_for_ctrl_"), std::string::npos);
    // break must be emitted.
    ASSERT_NE(code.find("break;"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_for_break.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 10);
        ASSERT_EQ(ret, 6);// 1+2+3 (stops at i=4)
        Call(s, type, "test", ret, 2);
        ASSERT_EQ(ret, 3);// 1+2 (n < 4, no break needed)
        Call(s, type, "test", ret, 0);
        ASSERT_EQ(ret, 0);// empty range
    });
}

// 纯算术局部变量链：local x = n + 1; local y = x * 2; return y。
// 整数特化中，快照将 n+1 和 x*2 均标注为 T_INT，
// x 和 y 均声明为 int64_t，return 直接返回 int64_t。
TEST(infer, test_spec_arith_chain) {
    const auto code = InferGetCCode("./infer/test_spec_arith_chain.lua");
    // Both int and float specializations must be declared.
    ASSERT_NE(code.find("int64_t flua_fn_test_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("double flua_fn_test_1(double n)"), std::string::npos);
    // x and y must be declared as native types (int64_t) in the int spec.
    ASSERT_NE(code.find("int64_t x ="), std::string::npos);
    ASSERT_NE(code.find("int64_t y ="), std::string::npos);
    // No CVar for x or y in the int specialization.
    ASSERT_EQ(code.find("CVar x"), std::string::npos);
    ASSERT_EQ(code.find("CVar y"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_arith_chain.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5);
        ASSERT_EQ(ret, 12);// (5+1)*2
        Call(s, type, "test", ret, 3);
        ASSERT_EQ(ret, 8);// (3+1)*2
        double dret = 0.0;
        Call(s, type, "test", dret, 1.5);
        ASSERT_DOUBLE_EQ(dret, 5.0);// (1.5+1)*2
    });
}

// repeat...until 循环内数学参数参与循环体算术运算。
// n 被用于 sum = sum + n（整数算术），使 n 成为数学参数。
// until 条件 i > 5 使用 TryCompileNativeBoolExpr 编译为原生布尔表达式。
TEST(infer, test_spec_repeat_arith) {
    const auto code = InferGetCCode("./infer/test_spec_repeat_arith.lua");
    // Both int and float specializations must be declared.
    ASSERT_NE(code.find("test_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("test_1(double n)"), std::string::npos);
    // Entry dispatcher must exist.
    ASSERT_NE(code.find("CVar flua_fn_test(VarClosure *_CL, CVar n)"), std::string::npos);
    // The do...while loop must be emitted.
    ASSERT_NE(code.find("do {"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_repeat_arith.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 3);
        ASSERT_EQ(ret, 15);// 3*5
        Call(s, type, "test", ret, 2);
        ASSERT_EQ(ret, 10);// 2*5
        double dret = 0.0;
        Call(s, type, "test", dret, 1.5);
        ASSERT_DOUBLE_EQ(dret, 7.5);// 1.5*5
    });
}

// Missing grammar cases: comparison-only math params (min/max/clamp patterns).
// Previously, functions that used parameters ONLY in comparison expressions
// (no arithmetic) were not detected as having math params.  After adding
// IsNativeComparisonExpr detection in HasArithmeticImprovement /
// ParamAffectsArithmetic, these functions are specialised and comparisons
// use TryCompileNativeBoolExpr to emit native C comparisons.

// min(a, b): comparison-only math params.
// Both a and b are detected as math params via the a < b comparison node.
// In the all-int specialization, the if condition must use native C comparison.
// test(3, 5) == 3, test(7, 2) == 2, test(4, 4) == 4.
TEST(infer, test_spec_min_param) {
    const auto code = InferGetCCode("./infer/test_spec_min_param.lua");
    // Both min and test must be specialised (two math params each).
    ASSERT_NE(code.find("min_0_0(int64_t a, int64_t b)"), std::string::npos);
    ASSERT_NE(code.find("test_0_0(int64_t a, int64_t b)"), std::string::npos);
    // Entry dispatchers must exist.
    ASSERT_NE(code.find("CVar flua_fn_min(VarClosure *_CL, CVar a, CVar b)"), std::string::npos);
    ASSERT_NE(code.find("CVar flua_fn_test(VarClosure *_CL, CVar a, CVar b)"), std::string::npos);
    // The int specialization must use a native C comparison, not IsTrue.
    ASSERT_NE(code.find("(a) < (b)"), std::string::npos);
    ASSERT_EQ(code.find("IsTrue"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_min_param.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 3, 5);
        ASSERT_EQ(ret, 3);
        Call(s, type, "test", ret, 7, 2);
        ASSERT_EQ(ret, 2);
        Call(s, type, "test", ret, 4, 4);
        ASSERT_EQ(ret, 4);
        double dret = 0.0;
        Call(s, type, "test", dret, 1.5, 2.5);
        ASSERT_DOUBLE_EQ(dret, 1.5);
        Call(s, type, "test", dret, 3.7, 1.2);
        ASSERT_DOUBLE_EQ(dret, 1.2);
    });
}

// max(a, b): comparison-only math params.
// Both a and b are detected as math params via the a > b comparison node.
// In the all-int specialization, the if condition must use native C comparison.
// test(3, 5) == 5, test(7, 2) == 7, test(4, 4) == 4.
TEST(infer, test_spec_max_param) {
    const auto code = InferGetCCode("./infer/test_spec_max_param.lua");
    // Both max and test must be specialised (two math params each).
    ASSERT_NE(code.find("max_0_0(int64_t a, int64_t b)"), std::string::npos);
    ASSERT_NE(code.find("test_0_0(int64_t a, int64_t b)"), std::string::npos);
    // Entry dispatchers must exist.
    ASSERT_NE(code.find("CVar flua_fn_max(VarClosure *_CL, CVar a, CVar b)"), std::string::npos);
    ASSERT_NE(code.find("CVar flua_fn_test(VarClosure *_CL, CVar a, CVar b)"), std::string::npos);
    // The int specialization must use a native C comparison, not IsTrue.
    ASSERT_NE(code.find("(a) > (b)"), std::string::npos);
    ASSERT_EQ(code.find("IsTrue"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_max_param.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 3, 5);
        ASSERT_EQ(ret, 5);
        Call(s, type, "test", ret, 7, 2);
        ASSERT_EQ(ret, 7);
        Call(s, type, "test", ret, 4, 4);
        ASSERT_EQ(ret, 4);
        double dret = 0.0;
        Call(s, type, "test", dret, 1.5, 2.5);
        ASSERT_DOUBLE_EQ(dret, 2.5);
        Call(s, type, "test", dret, 3.7, 1.2);
        ASSERT_DOUBLE_EQ(dret, 3.7);
    });
}

// clamp(x, lo, hi): three comparison-only math params.
// x, lo, hi are all detected as math params via x < lo and x > hi comparisons.
// 3 math params → 8 specializations (2^3).
// In the all-int specialization, both if conditions use native C comparisons.
// test(5,1,10)==5, test(0,1,10)==1, test(15,1,10)==10.
TEST(infer, test_spec_clamp_param) {
    const auto code = InferGetCCode("./infer/test_spec_clamp_param.lua");
    // All-int specialization (bitmask 0_0_0) must exist for clamp and test.
    ASSERT_NE(code.find("clamp_0_0_0(int64_t x, int64_t lo, int64_t hi)"), std::string::npos);
    ASSERT_NE(code.find("test_0_0_0(int64_t x, int64_t lo, int64_t hi)"), std::string::npos);
    // Entry dispatchers must exist.
    ASSERT_NE(code.find("CVar flua_fn_clamp(VarClosure *_CL, CVar x, CVar lo, CVar hi)"), std::string::npos);
    ASSERT_NE(code.find("CVar flua_fn_test(VarClosure *_CL, CVar x, CVar lo, CVar hi)"), std::string::npos);
    // Both if conditions must be emitted as native C comparisons.
    ASSERT_NE(code.find("(x) < (lo)"), std::string::npos);
    ASSERT_NE(code.find("(x) > (hi)"), std::string::npos);
    ASSERT_EQ(code.find("IsTrue"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_clamp_param.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5, 1, 10);
        ASSERT_EQ(ret, 5);// in range
        Call(s, type, "test", ret, 0, 1, 10);
        ASSERT_EQ(ret, 1);// below lo
        Call(s, type, "test", ret, 15, 1, 10);
        ASSERT_EQ(ret, 10);// above hi
        double dret = 0.0;
        Call(s, type, "test", dret, 5.5, 1.0, 10.0);
        ASSERT_DOUBLE_EQ(dret, 5.5);
        Call(s, type, "test", dret, 0.5, 1.0, 10.0);
        ASSERT_DOUBLE_EQ(dret, 1.0);
        Call(s, type, "test", dret, 15.5, 1.0, 10.0);
        ASSERT_DOUBLE_EQ(dret, 10.0);
    });
}

// 缺失语法补全：and/or 运算符 + for 循环 begin 表达式

// n or 2 のような OR 式を含む特化：乗算 * 3 が数学パラメータ検出のトリガー。
// Lua では整数（0 を含む）は常に真値なので n or 2 = n。
// 整数特化：local y = n or 2 は int64_t y = n にコンパイルされる（CVar 装箱なし）。
// 乗算 y * 3 は原生 int64_t 演算になる。
// test(5) == 15, test(0) == 0（0 は Lua 真値）, test(3.5) == 10.5。
TEST(infer, test_spec_or_param) {
    const auto code = InferGetCCode("./infer/test_spec_or_param.lua");
    // n must be specialised as math param (triggered by y * 3).
    ASSERT_NE(code.find("test_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("test_1(double n)"), std::string::npos);
    // In the int spec, y should be declared as int64_t (OR returns left when left is truthy).
    ASSERT_NE(code.find("int64_t y ="), std::string::npos);
    // No CVar y in int specialization.
    ASSERT_EQ(code.find("CVar y"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_or_param.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5);
        ASSERT_EQ(ret, 15);           // 5 or 2 = 5 (5 is truthy), 5 * 3 = 15
        Call(s, type, "test", ret, 0);// 0 is truthy in Lua: 0 or 2 = 0, 0 * 3 = 0
        ASSERT_EQ(ret, 0);
        double dret = 0.0;
        Call(s, type, "test", dret, 3.5);
        ASSERT_DOUBLE_EQ(dret, 10.5);// 3.5 or 2 = 3.5, 3.5 * 3 = 10.5
    });
}

// n and (n+1): Lua では整数は常に真値なので結果は常に (n+1)。
// n+1 という加算が数学パラメータ検出のトリガーとなる。
// 整数特化：AND は n を評価（ダミー）して n+1 の原生値を返す。
// test(5) == 6, test(0) == 1（0 は Lua 真値）, test(3.5) == 4.5。
TEST(infer, test_spec_and_param) {
    const auto code = InferGetCCode("./infer/test_spec_and_param.lua");
    // n must be specialised as math param (triggered by n + 1 inside AND).
    ASSERT_NE(code.find("test_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("test_1(double n)"), std::string::npos);
    // Entry dispatcher must exist.
    ASSERT_NE(code.find("CVar flua_fn_test(VarClosure *_CL, CVar n)"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_and_param.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5);
        ASSERT_EQ(ret, 6);            // 5 and 6 = 6
        Call(s, type, "test", ret, 0);// 0 is truthy in Lua: 0 and 1 = 1
        ASSERT_EQ(ret, 1);
        double dret = 0.0;
        Call(s, type, "test", dret, 3.5);
        ASSERT_DOUBLE_EQ(dret, 4.5);// 3.5 and 4.5 = 4.5
    });
}

// 数学参数 n 用作 for 循环的起始值（begin），而非上界。
// 整数特化中，ExpBegin = n 被快照标注为 T_INT，
// 使 CompileStmtForLoop 走 typed_int_for 路径，控制变量使用原生 int64_t。
// test(3) == 3+4+...+10 = 52, test(8) == 8+9+10 = 27, test(11) == 0（空区间）。
TEST(infer, test_spec_for_arith_begin) {
    const auto code = InferGetCCode("./infer/test_spec_for_arith_begin.lua");
    // Both int and float specializations must be declared.
    ASSERT_NE(code.find("test_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("test_1(double n)"), std::string::npos);
    // In the int specialization: native int64_t for-loop control variables.
    ASSERT_NE(code.find("int64_t flua_for_ctrl_"), std::string::npos);
    ASSERT_NE(code.find("int64_t flua_for_end_"), std::string::npos);
    // No dynamic CVar control variables in the int specialization.
    ASSERT_EQ(code.find("CVar flua_for_ctrl_"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_for_arith_begin.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 3);
        ASSERT_EQ(ret, 52);// 3+4+...+10
        Call(s, type, "test", ret, 8);
        ASSERT_EQ(ret, 27);// 8+9+10
        Call(s, type, "test", ret, 11);
        ASSERT_EQ(ret, 0);// empty range
    });
}

// 数学参数 n 作为 for 循环起始算术表达式（n + 1）。
// 整数特化中，ExpBegin = n+1 被快照标注为 T_INT，
// 使 CompileStmtForLoop 走 typed_int_for 路径（begin/end 全为 T_INT）。
// test(10) == 11+12+...+20 = 155, test(0) == 1+2+...+20 = 210, test(19) == 20。
TEST(infer, test_spec_for_arith_begin_expr) {
    const auto code = InferGetCCode("./infer/test_spec_for_arith_begin_expr.lua");
    // Both int and float specializations must be declared.
    ASSERT_NE(code.find("test_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("test_1(double n)"), std::string::npos);
    // In the int specialization: native int64_t for-loop control variables.
    ASSERT_NE(code.find("int64_t flua_for_ctrl_"), std::string::npos);
    ASSERT_NE(code.find("int64_t flua_for_end_"), std::string::npos);
    // No dynamic CVar control variables in the int specialization.
    ASSERT_EQ(code.find("CVar flua_for_ctrl_"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_for_arith_begin_expr.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 10);
        ASSERT_EQ(ret, 155);// 11+12+...+20
        Call(s, type, "test", ret, 0);
        ASSERT_EQ(ret, 210);// 1+2+...+20
        Call(s, type, "test", ret, 19);
        ASSERT_EQ(ret, 20);// just 20
    });
}

// Native BITAND in CompileBinop via return expression: return x & 10 where x is T_INT.
// Exercises the BITAND branch of the native arithmetic fast path (c_gen.cpp line 2396).
// 12 & 10 = 8.
TEST(infer, test_infer_native_binop_bitand) {
    const auto code = InferGetCCode("./infer/test_infer_native_binop_bitand.lua");
    ASSERT_NE(code.find("(int64_t)(x)"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_native_binop_bitand.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 8);
    });
}

// Native BITOR in CompileBinop via return expression: return x | 3 where x is T_INT.
// Exercises the BITOR branch of the native arithmetic fast path (c_gen.cpp line 2398).
// 12 | 3 = 15.
TEST(infer, test_infer_native_binop_bitor) {
    const auto code = InferGetCCode("./infer/test_infer_native_binop_bitor.lua");
    ASSERT_NE(code.find("(int64_t)(x)"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_native_binop_bitor.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 15);
    });
}

// Native XOR in CompileBinop via return expression: return x ~ 3 where x is T_INT.
// Exercises the XOR branch of the native arithmetic fast path (c_gen.cpp line 2400).
// 5 ~ 3 = 6.
TEST(infer, test_infer_native_binop_bitxor) {
    const auto code = InferGetCCode("./infer/test_infer_native_binop_bitxor.lua");
    ASSERT_NE(code.find("(int64_t)(x)"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_native_binop_bitxor.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 6);
    });
}

// Native LEFT_SHIFT in CompileBinop via return expression: return x << 4 where x is T_INT.
// Exercises the LEFT_SHIFT branch of the native arithmetic fast path using FlLShiftInt.
// 1 << 4 = 16.
TEST(infer, test_infer_native_binop_lshift) {
    const auto code = InferGetCCode("./infer/test_infer_native_binop_lshift.lua");
    ASSERT_NE(code.find("FlLShiftInt("), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_native_binop_lshift.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 16);
    });
}

// Native RIGHT_SHIFT in CompileBinop via return expression: return x >> 3 where x is T_INT.
// Exercises the RIGHT_SHIFT branch of the native arithmetic fast path using FlRShiftInt.
// 256 >> 3 = 32.
TEST(infer, test_infer_native_binop_rshift) {
    const auto code = InferGetCCode("./infer/test_infer_native_binop_rshift.lua");
    ASSERT_NE(code.find("FlRShiftInt("), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_native_binop_rshift.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 32);
    });
}

// Unary MINUS in InferArgTypeForSpec: exercises c_gen.cpp line 1392.
// In "-x + y", InferArgTypeForSpec is called on the -x unop operand, which
// recursively calls InferArgTypeForSpec on x (T_INT) -> returns T_INT.
// Both operands T_INT -> native fast path for PLUS. -3 + 7 = 4.
TEST(infer, test_infer_native_unop_minus_in_binop) {
    const auto code = InferGetCCode("./infer/test_infer_native_unop_minus_in_binop.lua");
    ASSERT_NE(code.find("(int64_t)(0ULL - (uint64_t)(x))"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_native_unop_minus_in_binop.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 4);
    });
}

// NUMBER_SIGN unop in InferArgTypeForSpec: exercises c_gen.cpp line 1401.
// In "#s + 0", InferArgTypeForSpec called on #s (NUMBER_SIGN) returns T_INT.
// Both operands T_INT -> native fast path for PLUS. #"hello" + 0 = 5.
TEST(infer, test_infer_native_unop_numsign_in_binop) {
    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_native_unop_numsign_in_binop.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 5);
    });
}

// Typed float native var assigned from a T_DYNAMIC function call: exercises
// c_gen.cpp lines 1735-1741 (CVar extraction path for typed native vars).
// local x = 1.0 -> double; x = helper() -> T_DYNAMIC; TryCompileNativeExpr
// fails, so rhs is compiled as CVar and .data_.f is extracted into x.
TEST(infer, test_infer_typed_float_var_cvar_assign) {
    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_typed_float_var_cvar_assign.lua", {.debug_mode = debug_mode});
        double ret = 0.0;
        Call(s, type, "test", ret);
        ASSERT_NEAR(ret, 3.0, 0.001);
    });
}

// Native STAR in CompileBinop: return expression with both operands typed T_INT.
// local x = 3 (T_INT), 4 = T_INT literal => native (x * 4) via CompileBinop fast path.
TEST(infer, test_infer_native_binop_star) {
    const auto code = InferGetCCode("./infer/test_infer_native_binop_star.lua");
    // Native multiplication must appear in the generated C code.
    ASSERT_NE(code.find("(int64_t)((uint64_t)(x) * (uint64_t)(4))"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_native_binop_star.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 12);
    });
}

// Native SLASH in CompileBinop: return expression with T_INT operand.
// local x = 3 (T_INT), x / 2 promotes both operands to double.
TEST(infer, test_infer_native_binop_slash) {
    const auto code = InferGetCCode("./infer/test_infer_native_binop_slash.lua");
    // Division must cast operands to double in the generated C code.
    ASSERT_NE(code.find("(double)(x)"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_native_binop_slash.lua", {.debug_mode = debug_mode});
        double ret = 0.0;
        Call(s, type, "test", ret);
        ASSERT_NEAR(ret, 1.5, 0.001);
    });
}

// Native POW in CompileBinop: return expression with T_INT operand.
// local x = 2 (T_INT), x ^ 10 uses pow() with double casts.
TEST(infer, test_infer_native_binop_pow) {
    const auto code = InferGetCCode("./infer/test_infer_native_binop_pow.lua");
    // pow() call must appear in the generated C code.
    ASSERT_NE(code.find("pow("), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_native_binop_pow.lua", {.debug_mode = debug_mode});
        double ret = 0.0;
        Call(s, type, "test", ret);
        ASSERT_NEAR(ret, 1024.0, 0.001);
    });
}

// Native DOUBLE_SLASH int in CompileBinop: return expression with T_INT operands.
// local x = 7 (T_INT), x // 2 uses FlFloorDivInt.
TEST(infer, test_infer_native_binop_floor_div_int) {
    const auto code = InferGetCCode("./infer/test_infer_native_binop_floor_div_int.lua");
    // FlFloorDivInt must be emitted for integer floor division.
    ASSERT_NE(code.find("FlFloorDivInt("), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_native_binop_floor_div_int.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 3);
    });
}

// Native DOUBLE_SLASH float in CompileBinop: return expression with T_FLOAT operand.
// local x = 7.0 (T_FLOAT), x // 2 uses floor(double/double).
TEST(infer, test_infer_native_binop_floor_div_float) {
    const auto code = InferGetCCode("./infer/test_infer_native_binop_floor_div_float.lua");
    // floor() call must appear in the generated C code.
    ASSERT_NE(code.find("floor("), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_native_binop_floor_div_float.lua", {.debug_mode = debug_mode});
        double ret = 0.0;
        Call(s, type, "test", ret);
        ASSERT_NEAR(ret, 3.0, 0.001);
    });
}

// Native MOD int in CompileBinop: return expression with T_INT operands.
// local x = 7 (T_INT), x % 3 uses FlModInt.
TEST(infer, test_infer_native_binop_mod_int) {
    const auto code = InferGetCCode("./infer/test_infer_native_binop_mod_int.lua");
    // FlModInt must be emitted for integer modulo.
    // C++ CGen expands FlModInt inline (__fl_ma % __fl_mb); the selfhost compiler calls FlModInt.
    ASSERT_TRUE(code.find("__fl_ma % __fl_mb") != std::string::npos || code.find("FlModInt(") != std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_native_binop_mod_int.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 1);
    });
}

// Native MOD float in CompileBinop: return expression with T_FLOAT operand.
// local x = 7.5 (T_FLOAT), x % 3 uses FlModFloat.
TEST(infer, test_infer_native_binop_mod_float) {
    const auto code = InferGetCCode("./infer/test_infer_native_binop_mod_float.lua");
    // FlModFloat must be emitted for float modulo.
    ASSERT_NE(code.find("FlModFloat("), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_native_binop_mod_float.lua", {.debug_mode = debug_mode});
        double ret = 0.0;
        Call(s, type, "test", ret);
        ASSERT_NEAR(ret, 1.5, 0.001);
    });
}

// Specializable function with for-in loop inside the body.
// Exercises type_inferencer.cpp CollectReturnExps for ForIn (lines 868-869).
// n is a math param (used in sum + n); the for-in traverses {1,2,3}.
// test(10) = 1+2+3 + 10 = 16.
TEST(infer, test_spec_for_in_body) {
    const auto code = InferGetCCode("./infer/test_spec_for_in_body.lua");
    ASSERT_NE(code.find("CVar flua_fn_test(VarClosure *_CL, CVar n)"), std::string::npos);
    ASSERT_NE(code.find("CVar sum = "), std::string::npos);
    // C++ CGen copies n into a flua_inl_* temp ("= (n);"); the selfhost compiler reads (n) in place.
    ASSERT_TRUE(code.find("= (n);") != std::string::npos || code.find("(n)") != std::string::npos);
    // C++ CGen materializes operands into flua_inl_a_* temps; the selfhost compiler inlines the
    // dynamic add instead and falls back to FlOpAdd for non-numeric operands.
    ASSERT_TRUE(code.find("flua_inl_a_") != std::string::npos || code.find("FlOpAdd(") != std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_for_in_body.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 10);
        ASSERT_EQ(ret, 16);
        Call(s, type, "test", ret, 0);
        ASSERT_EQ(ret, 6);
    });
}

// Specializable function with elseif where not all paths return via AllPathsReturn.
// Exercises type_inferencer.cpp lines 804-805 (elseif AllPathsReturn returns false
// when an elseif block itself does not return, preventing over-eager specialization).
// test(15) = 30, test(8) = 9, test(3) = 3.
TEST(infer, test_spec_elseif_no_all_return) {
    const auto code = InferGetCCode("./infer/test_spec_elseif_no_all_return.lua");
    ASSERT_NE(code.find("test_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("test_1(double n)"), std::string::npos);
    ASSERT_NE(code.find("CVar flua_fn_test(VarClosure *_CL, CVar n)"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_elseif_no_all_return.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 15);
        ASSERT_EQ(ret, 30);
        Call(s, type, "test", ret, 8);
        ASSERT_EQ(ret, 9);
        Call(s, type, "test", ret, 3);
        ASSERT_EQ(ret, 3);
    });
}

// Specializable function with a bare 'return' (no expression).
// Exercises type_inferencer.cpp line 847: CollectReturnExps pushes nullptr
// when the return statement has no expression list.
// test(5) = 10, test(-1) = nil (from bare return).
TEST(infer, test_spec_bare_return) {
    const auto code = InferGetCCode("./infer/test_spec_bare_return.lua");
    ASSERT_NE(code.find("test_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("test_1(double n)"), std::string::npos);
    ASSERT_NE(code.find("CVar flua_fn_test(VarClosure *_CL, CVar n)"), std::string::npos);
    ASSERT_NE(code.find("((n) * (2))"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_bare_return.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5);
        ASSERT_EQ(ret, 10);
    });
}

// For-loop with math param used only as loop bound or step; loop body does NOT use
// the loop variable in arithmetic expressions.
TEST(infer, test_count_loop) {
    const auto code = InferGetCCode("./infer/test_count_loop.lua");
    ASSERT_NE(code.find("count_to_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("count_to_1(double n)"), std::string::npos);
    ASSERT_NE(code.find("count_from_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("count_from_1(double n)"), std::string::npos);
    ASSERT_NE(code.find("count_step_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("count_step_1(double n)"), std::string::npos);
    ASSERT_NE(code.find("int64_t i = flua_for_ctrl_"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_count_loop.lua", {.debug_mode = debug_mode});
        int r = 0;

        Call(s, type, "test_count_to", r, 5);
        ASSERT_EQ(r, 5);
        Call(s, type, "test_count_to", r, 0);
        ASSERT_EQ(r, 0);
        Call(s, type, "test_count_to", r, 100);
        ASSERT_EQ(r, 100);

        Call(s, type, "test_count_from", r, 5);
        ASSERT_EQ(r, 5);
        Call(s, type, "test_count_from", r, 1);
        ASSERT_EQ(r, 1);
        Call(s, type, "test_count_from", r, 10);
        ASSERT_EQ(r, 10);

        Call(s, type, "test_count_step", r, 5);
        ASSERT_EQ(r, 21);
        Call(s, type, "test_count_step", r, 10);
        ASSERT_EQ(r, 11);
        Call(s, type, "test_count_step", r, 1);
        ASSERT_EQ(r, 101);
    });
}

// 遗漏语法补全测试

// NOT_EQUAL (~=) 在 if 条件中生成原生 C 不等比较。
// n 通过 n + 1 算术运算被识别为数学参数；if 条件 n ~= 0 应发出 (n) != (0)。
// test(0) == 0, test(1) == 2, test(5) == 6, test(-1) == 0（-1+1=0）。
TEST(infer, test_native_bool_not_equal_if) {
    const auto code = InferGetCCode("./infer/test_native_bool_not_equal_if.lua");
    // n is a math param (triggered by n + 1).
    ASSERT_NE(code.find("test_0(int64_t n)"), std::string::npos);
    // The if condition must use a native != comparison, not IsTrue.
    ASSERT_NE(code.find("((n) != (0))"), std::string::npos);
    ASSERT_EQ(code.find("IsTrue"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_native_bool_not_equal_if.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 0);
        ASSERT_EQ(ret, 0);
        Call(s, type, "test", ret, 1);
        ASSERT_EQ(ret, 2);
        Call(s, type, "test", ret, 5);
        ASSERT_EQ(ret, 6);
        Call(s, type, "test", ret, -1);
        ASSERT_EQ(ret, 0);
    });
}

// LESS_EQUAL (<=) 和 MORE_EQUAL (>=) 作为唯一比较运算触发数学参数特化。
// clamp_le 仅含 <= 和 >= 比较，不含算术运算，验证这两种运算符同样能被
// IsNativeComparisonExpr 识别并触发 HasComparisonOperandTypeChange。
// test(5, 1, 10) == 5, test(0, 1, 10) == 1, test(15, 1, 10) == 10.
TEST(infer, test_spec_clamp_le) {
    const auto code = InferGetCCode("./infer/test_spec_clamp_le.lua");
    // clamp_le and test must both be specialised (three math params each).
    ASSERT_NE(code.find("clamp_le_0_0_0(int64_t x, int64_t lo, int64_t hi)"), std::string::npos);
    ASSERT_NE(code.find("test_0_0_0(int64_t x, int64_t lo, int64_t hi)"), std::string::npos);
    // Entry dispatchers must exist.
    ASSERT_NE(code.find("CVar flua_fn_clamp_le(VarClosure *_CL, CVar x, CVar lo, CVar hi)"), std::string::npos);
    ASSERT_NE(code.find("CVar flua_fn_test(VarClosure *_CL, CVar x, CVar lo, CVar hi)"), std::string::npos);
    // Both if conditions must use native C comparisons.
    ASSERT_NE(code.find("(x) <= (lo)"), std::string::npos);
    ASSERT_NE(code.find("(x) >= (hi)"), std::string::npos);
    ASSERT_EQ(code.find("IsTrue"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_clamp_le.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5, 1, 10);
        ASSERT_EQ(ret, 5);// in range
        Call(s, type, "test", ret, 0, 1, 10);
        ASSERT_EQ(ret, 1);// below lo (0 <= 1)
        Call(s, type, "test", ret, 15, 1, 10);
        ASSERT_EQ(ret, 10);// above hi (15 >= 10)
        Call(s, type, "test", ret, 1, 1, 10);
        ASSERT_EQ(ret, 1);// x == lo → x <= lo, returns lo
        Call(s, type, "test", ret, 10, 1, 10);
        ASSERT_EQ(ret, 10);// x == hi → x >= hi, returns hi
        double dret = 0.0;
        Call(s, type, "test", dret, 5.5, 1.0, 10.0);
        ASSERT_DOUBLE_EQ(dret, 5.5);
        Call(s, type, "test", dret, 0.5, 1.0, 10.0);
        ASSERT_DOUBLE_EQ(dret, 1.0);
        Call(s, type, "test", dret, 15.5, 1.0, 10.0);
        ASSERT_DOUBLE_EQ(dret, 10.0);
    });
}

// "local f = function(n) ... end" 在顶层与 "local function f(n) ... end" 等价，
// 经预处理转换后应参与数学参数特化流程。
// square(n) = n*n：n 是数学参数，int 特化返回 int64_t。
// test(n) 调用 square(n)：通过 HasMathCallImprovement 传递特化。
// test(3) == 9, test(4) == 16, test(2.0) == 4.0.
TEST(infer, test_spec_funcdef_assignment) {
    const auto code = InferGetCCode("./infer/test_spec_funcdef_assignment.lua");
    // square must be specialised via the functiondef assignment conversion.
    ASSERT_NE(code.find("square_0(int64_t n)"), std::string::npos);
    // test must be specialised too (math call improvement via square).
    ASSERT_NE(code.find("test_0(int64_t n)"), std::string::npos);
    // Entry dispatchers must exist.
    ASSERT_NE(code.find("CVar flua_fn_square(VarClosure *_CL, CVar n)"), std::string::npos);
    ASSERT_NE(code.find("CVar flua_fn_test(VarClosure *_CL, CVar n)"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_funcdef_assignment.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 3);
        ASSERT_EQ(ret, 9);
        Call(s, type, "test", ret, 4);
        ASSERT_EQ(ret, 16);
        Call(s, type, "test", ret, 0);
        ASSERT_EQ(ret, 0);
        double dret = 0.0;
        Call(s, type, "test", dret, 2.0);
        ASSERT_DOUBLE_EQ(dret, 4.0);
        Call(s, type, "test", dret, 1.5);
        ASSERT_DOUBLE_EQ(dret, 2.25);
    });
}

// 遗漏语法补全测试（二）

// not (comparison) 作为 if 条件，直接使用数学参数（无局部变量中间体）。
// n 通过 n < 0（IsNativeComparisonExpr: LESS）和算术 n + 1 被识别为数学参数。
// if 条件 not (n < 0) 应生成原生 C 布尔 !((n) < (0))，不使用 IsTrue。
// test(5) == 6, test(0) == 1, test(-1) == 0.
TEST(infer, test_spec_not_if_cond) {
    const auto code = InferGetCCode("./infer/test_spec_not_if_cond.lua");
    // n is a math param (triggered by both n < 0 comparison and n + 1 arithmetic).
    ASSERT_NE(code.find("test_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("test_1(double n)"), std::string::npos);
    // The if condition must use a native negated comparison, not IsTrue.
    ASSERT_NE(code.find("!((n) < (0))"), std::string::npos);
    ASSERT_EQ(code.find("IsTrue"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_not_if_cond.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5);
        ASSERT_EQ(ret, 6);
        Call(s, type, "test", ret, 0);
        ASSERT_EQ(ret, 1);
        Call(s, type, "test", ret, -1);
        ASSERT_EQ(ret, 0);
        double dret = 0.0;
        Call(s, type, "test", dret, 5.5);
        ASSERT_DOUBLE_EQ(dret, 6.5);
        Call(s, type, "test", dret, -0.5);
        ASSERT_DOUBLE_EQ(dret, 0.0);
    });
}

// 复合 and 条件：if a > 0 and b > 0 then。
// a 和 b 均通过比较（IsNativeComparisonExpr: MORE）和算术 a + b 被识别为数学参数。
// and 走 CompileBinop 短路。
// test(3, 4) == 7, test(-1, 4) == 0, test(3, -1) == 0, test(0, 0) == 0.
TEST(infer, test_spec_and_cond) {
    const auto code = InferGetCCode("./infer/test_spec_and_cond.lua");
    // Both a and b are math params.
    ASSERT_NE(code.find("test_0_0(int64_t a, int64_t b)"), std::string::npos);
    ASSERT_NE(code.find("test_1_1(double a, double b)"), std::string::npos);
    // Entry dispatcher must exist.
    ASSERT_NE(code.find("CVar flua_fn_test(VarClosure *_CL, CVar a, CVar b)"), std::string::npos);
    // and 走 CompileBinop 短路，条件里会出现 IsTrue。

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_and_cond.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 3, 4);
        ASSERT_EQ(ret, 7);
        Call(s, type, "test", ret, -1, 4);
        ASSERT_EQ(ret, 0);
        Call(s, type, "test", ret, 3, -1);
        ASSERT_EQ(ret, 0);
        Call(s, type, "test", ret, 0, 0);
        ASSERT_EQ(ret, 0);
        double dret = 0.0;
        Call(s, type, "test", dret, 1.5, 2.5);
        ASSERT_DOUBLE_EQ(dret, 4.0);
        Call(s, type, "test", dret, -1.0, 2.5);
        ASSERT_DOUBLE_EQ(dret, 0.0);
    });
}

TEST(infer, test_spec_and_shortcircuit) {
    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_and_shortcircuit.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 0);
        ASSERT_EQ(ret, 0);
        Call(s, type, "test", ret, 2);
        ASSERT_EQ(ret, 101);
    });
}

// 复合 or 条件：if n < 0 or n > 10 then。
// n 通过比较（IsNativeComparisonExpr: LESS, MORE）和算术 n + 1 被识别为数学参数。
// or 走 CompileBinop 短路。
// test(5) == 6, test(-1) == 0, test(11) == 0, test(0) == 1, test(10) == 11.
TEST(infer, test_spec_or_cond) {
    const auto code = InferGetCCode("./infer/test_spec_or_cond.lua");
    // n is a math param.
    ASSERT_NE(code.find("test_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("test_1(double n)"), std::string::npos);
    // Entry dispatcher must exist.
    ASSERT_NE(code.find("CVar flua_fn_test(VarClosure *_CL, CVar n)"), std::string::npos);
    // or 走 CompileBinop 短路，条件里会出现 IsTrue。

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_or_cond.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5);
        ASSERT_EQ(ret, 6);
        Call(s, type, "test", ret, -1);
        ASSERT_EQ(ret, 0);
        Call(s, type, "test", ret, 11);
        ASSERT_EQ(ret, 0);
        Call(s, type, "test", ret, 0);
        ASSERT_EQ(ret, 1);
        Call(s, type, "test", ret, 10);
        ASSERT_EQ(ret, 11);
        double dret = 0.0;
        Call(s, type, "test", dret, 5.5);
        ASSERT_DOUBLE_EQ(dret, 6.5);
        Call(s, type, "test", dret, -0.5);
        ASSERT_DOUBLE_EQ(dret, 0.0);
        Call(s, type, "test", dret, 10.5);
        ASSERT_DOUBLE_EQ(dret, 0.0);
    });
}

// while 循环条件 not (comparison)，直接使用数学参数（无局部变量中间体）。
// n 通过比较（LESS）和算术（s + n, n - 1）被识别为数学参数。
// while 条件 not (n < 0) 应生成原生 C 布尔 !((n) < (0))，不使用 IsTrue。
// test(0) == 0, test(1) == 1, test(5) == 15 (= 5+4+3+2+1+0).
TEST(infer, test_spec_while_not_cond) {
    const auto code = InferGetCCode("./infer/test_spec_while_not_cond.lua");
    // n is a math param (triggered by arithmetic and comparison).
    ASSERT_NE(code.find("test_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("test_1(double n)"), std::string::npos);
    // The while condition must use a native negated comparison, not IsTrue.
    ASSERT_NE(code.find("!((n) < (0))"), std::string::npos);
    ASSERT_EQ(code.find("IsTrue"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_while_not_cond.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 0);
        ASSERT_EQ(ret, 0);
        Call(s, type, "test", ret, 1);
        ASSERT_EQ(ret, 1);
        Call(s, type, "test", ret, 5);
        ASSERT_EQ(ret, 15);
        double dret = 0.0;
        Call(s, type, "test", dret, 3.0);
        ASSERT_DOUBLE_EQ(dret, 6.0);// 3.0 + 2.0 + 1.0 + 0.0
    });
}

// .. 拼接运算符与算术运算共存时，不应阻止 n 的数学参数特化。
// n 通过算术 n + 1 被识别为数学参数；拼接结果为 T_DYNAMIC，
// 不在 IsArithmeticExpr 中，因此不干扰特化发现流程。
// test(5) == 6, test(0) == 1, test(-1) == 0, test(3) == 4.
TEST(infer, test_spec_concat_no_interfere) {
    const auto code = InferGetCCode("./infer/test_spec_concat_no_interfere.lua");
    // n IS a math param (triggered by n + 1).
    ASSERT_NE(code.find("test_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("test_1(double n)"), std::string::npos);
    // Entry dispatcher must exist.
    ASSERT_NE(code.find("CVar flua_fn_test(VarClosure *_CL, CVar n)"), std::string::npos);
    // The arithmetic n + 1 must use the native int fast path.
    ASSERT_NE(code.find("((n) + (1))"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_concat_no_interfere.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5);
        ASSERT_EQ(ret, 6);
        Call(s, type, "test", ret, 0);
        ASSERT_EQ(ret, 1);
        Call(s, type, "test", ret, -1);
        ASSERT_EQ(ret, 0);
        Call(s, type, "test", ret, 3);
        ASSERT_EQ(ret, 4);
        double dret = 0.0;
        Call(s, type, "test", dret, 2.5);
        ASSERT_DOUBLE_EQ(dret, 3.5);
    });
}

// 仅含 and/or 运算符（无算术、无有序比较）的函数不应被特化。
// a 和 b 仅用于 and 运算，可接受任意 Lua 类型（nil、字符串、数值等），
// ParamAffectsArithmetic 对两者均返回 false，不会生成特化版本。
TEST(infer, test_spec_and_or_only_no_spec) {
    const auto code = InferGetCCode("./infer/test_spec_and_or_only_no_spec.lua");
    // No specialization should be generated: no test_0 or test_1 variants.
    ASSERT_EQ(code.find("test_0("), std::string::npos);
    ASSERT_EQ(code.find("test_1("), std::string::npos);
    // Only the generic CVar entry function should exist.
    ASSERT_NE(code.find("CVar flua_fn_test(VarClosure *_CL, CVar a, CVar b)"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_and_or_only_no_spec.lua", {.debug_mode = debug_mode});
        int ret = 0;
        // In Lua: 1 and 2 = 2, 0 and 2 = 2 (0 is truthy), 3 and 4 = 4.
        Call(s, type, "test", ret, 1, 2);
        ASSERT_EQ(ret, 2);
        Call(s, type, "test", ret, 0, 2);
        ASSERT_EQ(ret, 2);
        Call(s, type, "test", ret, 3, 4);
        ASSERT_EQ(ret, 4);
    });
}

// Bug fixes: repeat...until scope and local-var degraded-expression guard.

// Bug 1 & 3 fix: repeat...until where the until condition uses a local variable
// declared inside the repeat block.
//
// Bug 3 (TypeInferencer): before the fix, InferNode(Repeat) called
//   InferBlock(block, true) which exits the scope, so InferNode(until_exp)
//   could not see `step` as T_INT — it fell back to T_DYNAMIC, preventing the
//   native comparison from being emitted.
//
// Bug 1 (FuncBodyCompiler): before the fix, CompileScopedBlock exited
//   NativeVarScope before CompileCondBoolExpr ran. GetNativeVarType("step")
//   then returned T_DYNAMIC, so CompileVar emitted the raw `int64_t step`
//   as if it were a CVar, causing a C compile error (struct/scalar mismatch).
//
// After both fixes the int specialisation declares step as int64_t and emits
// `if ((step) >= (n)) break;` as a native C comparison.
// test(5) == 5, test(3) == 3, test(10) == 10.
TEST(infer, test_spec_repeat_local_until) {
    const auto code = InferGetCCode("./infer/test_spec_repeat_local_until.lua");
    // n is a math param (sum = sum + step where step = n involves arithmetic).
    ASSERT_NE(code.find("test_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("test_1(double n)"), std::string::npos);
    // In the int specialization: step must be declared as int64_t (not CVar).
    ASSERT_NE(code.find("int64_t step = n;"), std::string::npos);
    // Bug 3 fix: the until condition uses a native C comparison, not IsTrue.
    ASSERT_NE(code.find("(step) >= (n)"), std::string::npos);
    // No temp bool variable for the until condition.
    ASSERT_EQ(code.find("flua_rbt_"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_repeat_local_until.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5);
        ASSERT_EQ(ret, 5);
        Call(s, type, "test", ret, 3);
        ASSERT_EQ(ret, 3);
        Call(s, type, "test", ret, 10);
        ASSERT_EQ(ret, 10);
        double dret = 0.0;
        Call(s, type, "test", dret, 2.5);
        ASSERT_DOUBLE_EQ(dret, 2.5);
    });
}

// Bug 2 fix: local variable initialised with a binop (n + 1) that is later
// reassigned to a float literal (0.5).
//
// Post-processing in InferBlock sets the binop node's type to T_DYNAMIC
// (MergeType(T_INT, T_FLOAT) == T_DYNAMIC).  Before the fix, the
// is_degraded_literal guard only covered kNumber literals, so InferArgTypeForSpec
// still returned T_INT for `n + 1` and x was incorrectly declared as int64_t.
// Then `x = 0.5` was silently truncated to 0, making test(-1) return 0 instead
// of 0.5.
//
// After the fix, is_degraded_expression covers kBinop (and kUnop), so x is
// correctly declared as CVar throughout.
// test(5) == 6 (n+1 path), test(-1) == 0.5 (0.5 path).
TEST(infer, test_spec_local_degraded_binop) {
    const auto code = InferGetCCode("./infer/test_spec_local_degraded_binop.lua");
    // x becomes double in the specialized variants (CVar x only exists in the
    // dynamic deopt variant, which is stripped before scanning).
    ASSERT_NE(code.find("double x = "), std::string::npos);
    ASSERT_EQ(code.find("CVar x"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_local_degraded_binop.lua", {.debug_mode = debug_mode});
        // Bug 2: before fix test(-1) returned 0 (silently truncated); must be 0.5.
        double dret = 0.0;
        Call(s, type, "test", dret, -1);
        ASSERT_DOUBLE_EQ(dret, 0.5);
        double dret2 = 0.0;
        Call(s, type, "test", dret2, 5);
        ASSERT_DOUBLE_EQ(dret2, 6.0);
    });
}

// Bug 1 fix: CVar fallback for typed-native-var assignment must check the CVar
// type and throw FakeluaThrowError for non-numeric values instead of silently
// reading a garbage int64_t/double from the wrong union field.

// Bug 1 fix – typed int path.
// n is a math param (n + 1 triggers specialisation → test_0(int64_t n)).
// Inside the spec, `n = make_int(n)` goes through the CVar fallback because
// make_int() is not specialised.
// The generated code must contain the numeric type guard that emits
// FakeluaThrowError for non-int/float CVars (instead of the old ternary that
// blindly read .data_.f and cast it).
// Runtime: make_int returns the same integer, so test(5) = 5+6 = 11.
TEST(infer, test_spec_assign_nonnumeric_typed_int) {
    const auto code = InferGetCCode("./infer/test_spec_assign_nonnumeric_typed_int.lua");
    // n must be a math param; it is reassigned from a CVar-returning call, so the
    // int-entry clone takes n via __fl_param_n into a dynamic CVar slot.
    ASSERT_NE(code.find("test_0(int64_t __fl_param_n)"), std::string::npos);
    ASSERT_NE(code.find("CVar n = (CVar){.type_ = VAR_INT, .data_.i = (int64_t)(__fl_param_n)};"), std::string::npos);
    // The old unconditional ternary must no longer appear.
    ASSERT_EQ(code.find(".type_ == VAR_INT) ? "), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_assign_nonnumeric_typed_int.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5);
        ASSERT_EQ(ret, 11);// x=6, n=make_int(5)=5, return 5+6
        Call(s, type, "test", ret, 3);
        ASSERT_EQ(ret, 7);// x=4, n=make_int(3)=3, return 3+4
    });
}

// Bug 1 fix – typed float path.
// n is a math param (n + 1.0 triggers float specialisation → test_1(double n)).
// Inside the float spec, `n = make_float(n)` goes through the CVar fallback.
// The generated code must contain the numeric type guard that emits
// FakeluaThrowError for non-float/int CVars.
// Runtime: make_float returns the same value, so test(2.5) = 2.5 + 3.5 = 6.0.
TEST(infer, test_spec_assign_nonnumeric_typed_float) {
    const auto code = InferGetCCode("./infer/test_spec_assign_nonnumeric_typed_float.lua");
    // n must be specialised as a math param (float spec); it is reassigned from a
    // CVar-returning call, so the float-entry clone takes n via __fl_param_n into a dynamic CVar slot.
    ASSERT_NE(code.find("test_1(double __fl_param_n)"), std::string::npos);
    ASSERT_NE(code.find("CVar n = (CVar){.type_ = VAR_FLOAT, .data_.f = (double)(__fl_param_n)};"), std::string::npos);
    // The old unconditional ternary must no longer appear.
    ASSERT_EQ(code.find(".type_ == VAR_FLOAT) ? "), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_assign_nonnumeric_typed_float.lua", {.debug_mode = debug_mode});
        double dret = 0.0;
        Call(s, type, "test", dret, 2.5);
        ASSERT_DOUBLE_EQ(dret, 6.0);// x=3.5, n=make_float(2.5)=2.5, return 2.5+3.5
        Call(s, type, "test", dret, 1.0);
        ASSERT_DOUBLE_EQ(dret, 3.0);// x=2.0, n=make_float(1.0)=1.0, return 1.0+2.0
    });
}

// Bug 2 fix: spec_param_types_ must be erased when a math param is reassigned
// through the CVar fallback path, so that InferArgTypeForSpec falls through to
// GetNativeVarType (which still returns T_INT since n is int64_t in the spec).

// n is a math param (n + 1 in the return triggers specialisation).
// `n = cvar_helper(n)` reassigns n via the CVar fallback (cvar_helper is not
// specialised).  After Bug 2 fix, spec_param_types_["n"] is erased; subsequent
// InferArgTypeForSpec uses GetNativeVarType which returns T_INT, so
// `return n + 1` is still compiled as native int64_t arithmetic.
// test(5) = cvar_helper(5)+1 = 7+1 = 8.
TEST(infer, test_spec_reassign_param_cvar_path) {
    const auto code = InferGetCCode("./infer/test_spec_reassign_param_cvar_path.lua");
    // n must be specialised as a math param.
    ASSERT_NE(code.find("test_0(int64_t n)"), std::string::npos);
    // The return expression must use native arithmetic after the CVar reassign.
    ASSERT_NE(code.find("((n) + (1))"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_reassign_param_cvar_path.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5);
        ASSERT_EQ(ret, 8);// n=cvar_helper(5)=7, return 7+1
        Call(s, type, "test", ret, 10);
        ASSERT_EQ(ret, 13);// n=cvar_helper(10)=12, return 12+1
        Call(s, type, "test", ret, 0);
        ASSERT_EQ(ret, 3);// n=cvar_helper(0)=2, return 2+1
    });
}

// 文件级数值局部常量特化

// 文件级整数常量 N = 100 应生成 static const int64_t，
// 函数 test() 内 for i = 1, N 的边界应为 T_INT，
// sum 累加结果应声明为 int64_t。test() = N*(N+1)/2 = 5050。
TEST(infer, test_global_const_int) {
    const auto code = InferGetCCode("./infer/test_global_const_int.lua");
    // 文件级常量应生成 static const int64_t，而非 CVar。
    ASSERT_NE(code.find("static const int64_t N = 100;"), std::string::npos);
    ASSERT_EQ(code.find("static const CVar N"), std::string::npos);
    // 循环累加变量应为 int64_t（T_INT 推断）。
    ASSERT_NE(code.find("int64_t sum = 0;"), std::string::npos);
    ASSERT_EQ(code.find("CVar sum"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_global_const_int.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 5050);
    });
}

// 文件级浮点常量 PI = 3.14159 应生成 static const double。
// test(r) 中 PI * r * r：r 通过与 PI 的算术运算成为数学参数，
// 生成 test_0(int64_t r) / test_1(double r) 特化版本。
TEST(infer, test_global_const_float) {
    const auto code = InferGetCCode("./infer/test_global_const_float.lua");
    // 文件级常量应生成 static const double，而非 CVar。
    ASSERT_NE(code.find("static const double PI ="), std::string::npos);
    ASSERT_EQ(code.find("static const CVar PI"), std::string::npos);
    // r 因与 PI（T_FLOAT）参与乘法而成为数学参数，生成特化版本。
    ASSERT_NE(code.find("test_0(int64_t r)"), std::string::npos);
    ASSERT_NE(code.find("test_1(double r)"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_global_const_float.lua", {.debug_mode = debug_mode});
        double dret = 0.0;
        Call(s, type, "test", dret, 1.0);
        ASSERT_NEAR(dret, 3.14159, 1e-5);
        Call(s, type, "test", dret, 2.0);
        ASSERT_NEAR(dret, 3.14159 * 4.0, 1e-4);
    });
}

// 文件级 local 绑定 ≡ C++ const（字面量或复杂初值均然）。整槽再赋必须编译期报错并带 Lua 位置。
// 复杂初值仍经 __fakelua_init 写一次（见 test_global_init_multi_names_funcall / test_global_const_complex_reassign）。
TEST(infer, test_global_const_reassigned_not_const) {
    const auto s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    try {
        CompileFile(s, "./infer/test_global_const_reassigned.lua", {});
        FakeluaDeleteState(s);
        FAIL() << "reassigning a file-level numeric constant should fail at compile time";
    } catch (const std::exception &e) {
        const std::string msg = e.what();
        EXPECT_NE(msg.find("cannot reassign file-level constant 'next_bot_id'"), std::string::npos);
        EXPECT_NE(msg.find("test_global_const_reassigned.lua"), std::string::npos);
        FakeluaDeleteState(s);
    }
}

TEST(infer, test_global_const_reassign_dynamic) {
    const auto s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    try {
        CompileFile(s, "./infer/test_global_const_reassign_dynamic.lua", {});
        FakeluaDeleteState(s);
        FAIL() << "reassigning a file-level numeric constant with a runtime value should fail";
    } catch (const std::exception &e) {
        const std::string msg = e.what();
        EXPECT_NE(msg.find("cannot reassign file-level constant 'map_width'"), std::string::npos);
        EXPECT_NE(msg.find("test_global_const_reassign_dynamic.lua"), std::string::npos);
        FakeluaDeleteState(s);
    }
}

// ---------------------------------------------------------------------------
// func() + func() and func(func()) — return expression contains function-call
// results used in arithmetic or as arguments to another call.  These patterns
// are handled by the snapshot-regenerating fixpoint: RunTrialInference is
// re-run with callee-return-type hints injected via ResolveCallReturnType,
// so function-call nodes in the snapshot carry the callee's actual return type.
// No local vars are involved, so no pinned_vars_ logic is needed here.
// ---------------------------------------------------------------------------

// caller returns func(n) + func(n): arithmetic of two function-call results.
// func is a math-param function (n*2).  The return-type inferencer must resolve
// both func(n) calls to T_INT via assumed_ret and compute T_INT + T_INT = T_INT.
// caller(5) == 20, caller(3) == 12.
TEST(infer, test_spec_return_arith_of_calls) {
    const auto code = InferGetCCode("./infer/test_spec_return_arith_of_calls.lua");
    // func must be specialized.
    ASSERT_NE(code.find("int64_t flua_fn_func_0(int64_t n)"), std::string::npos);
    // caller must be specialized too (func(n) arg n improves in all_int).
    ASSERT_NE(code.find("int64_t flua_fn_caller_0(int64_t n)"), std::string::npos);
    // The CVar dispatcher for caller must also exist for runtime polymorphism.
    ASSERT_NE(code.find("CVar flua_fn_caller(VarClosure *_CL, CVar n)"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_return_arith_of_calls.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "caller", ret, 5);
        ASSERT_EQ(ret, 20);
        Call(s, type, "caller", ret, 3);
        ASSERT_EQ(ret, 12);
        double dret = 0.0;
        Call(s, type, "caller", dret, 2.5);
        ASSERT_DOUBLE_EQ(dret, 10.0);
    });
}

// caller returns f(f(n)): the inner f(n) result is passed as argument to the
// outer f.  f is a math-param function (n+1).  EvalReturnExpType must recurse
// into the inner call to determine its type (T_INT), then use that as the arg
// type for the outer call, yielding a T_INT return for caller.
// caller(5) == 7, caller(3) == 5.
TEST(infer, test_spec_return_call_arg_is_call) {
    const auto code = InferGetCCode("./infer/test_spec_return_call_arg_is_call.lua");
    // f must be specialized.
    ASSERT_NE(code.find("int64_t flua_fn_f_0(int64_t n)"), std::string::npos);
    // caller must be specialized.
    ASSERT_NE(code.find("int64_t flua_fn_caller_0(int64_t n)"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_return_call_arg_is_call.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "caller", ret, 5);
        ASSERT_EQ(ret, 7);
        Call(s, type, "caller", ret, 3);
        ASSERT_EQ(ret, 5);
        double dret = 0.0;
        Call(s, type, "caller", dret, 2.5);
        ASSERT_DOUBLE_EQ(dret, 4.5);
    });
}

// caller returns func1(func2(n)): func2's result is used as argument to func1.
// Both func2 (n*2) and func1 (n+1) are math-param functions.  The inferencer
// must resolve func2(n) -> T_INT, use that as func1's arg type (bitmask=0),
// and return func1's T_INT result, giving caller a native int64_t return.
// caller(5) == 11, caller(3) == 7.
TEST(infer, test_spec_return_call_arg_is_other_call) {
    const auto code = InferGetCCode("./infer/test_spec_return_call_arg_is_other_call.lua");
    // Both func1 and func2 must be specialized.
    ASSERT_NE(code.find("int64_t flua_fn_func2_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("int64_t flua_fn_func1_0(int64_t n)"), std::string::npos);
    // caller must be specialized.
    ASSERT_NE(code.find("int64_t flua_fn_caller_0(int64_t n)"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_return_call_arg_is_other_call.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "caller", ret, 5);
        ASSERT_EQ(ret, 11);
        Call(s, type, "caller", ret, 3);
        ASSERT_EQ(ret, 7);
        double dret = 0.0;
        Call(s, type, "caller", dret, 2.5);
        ASSERT_DOUBLE_EQ(dret, 6.0);
    });
}

// local variable declared INSIDE a nested if-block, initialised from a math
// function call.  With the snapshot-regenerating fixpoint, the call node gets
// func's T_INT return type injected via ResolveCallReturnType, so x and
// "return x+1" are T_INT in the snapshot and outer gets a native int64_t
// return specialization.
TEST(infer, test_spec_local_var_in_if) {
    const auto code = InferGetCCode("./infer/test_spec_local_var_in_if.lua");
    // func must be specialized (has direct arithmetic n*2).
    ASSERT_NE(code.find("int64_t flua_fn_func_0(int64_t n)"), std::string::npos);
    // outer must also be specialized with int64_t return, not CVar.
    // Without the fix this assertion would fail (outer_0 returns CVar).
    ASSERT_NE(code.find("int64_t flua_fn_outer_0(int64_t n)"), std::string::npos);
    // The local x inside the if block must be declared as int64_t.
    ASSERT_NE(code.find("int64_t x ="), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_local_var_in_if.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "outer", ret, 5);
        ASSERT_EQ(ret, 11);// 5*2 + 1
        Call(s, type, "outer", ret, -1);
        ASSERT_EQ(ret, 0);
        double dret = 0.0;
        Call(s, type, "outer", dret, 2.5);
        ASSERT_DOUBLE_EQ(dret, 6.0);// 2.5*2 + 1
    });
}

// 三层链：inner→middle→outer，验证快照再生成不动点正确传播被调函数返回类型。
// inner(n) 返回 n*2（T_INT），middle(n) 在 if 块内将 inner(n) 赋给局部变量 r，
// 返回 r+1；outer(n) 直接返回 middle(n)。
// 关键：middle 的快照需要 inner 的返回类型（T_INT）注入才能把 r 和 r+1 识别为 T_INT；
// outer 则需要 middle 的返回类型（T_INT）才能得到原生整数返回。
// 若快照再生成不工作，inner/middle 的返回均为 T_DYNAMIC，outer_0 将返回 CVar。
TEST(infer, test_spec_callee_return_propagates_in_local) {
    const auto code = InferGetCCode("./infer/test_spec_callee_return_propagates_in_local.lua");
    // inner 因直接算术而特化。
    ASSERT_NE(code.find("int64_t flua_fn_inner_0(int64_t n)"), std::string::npos);
    // middle 的返回类型因快照注入 inner 返回类型而得到 T_INT，生成原生整数返回。
    ASSERT_NE(code.find("int64_t flua_fn_middle_0(int64_t n)"), std::string::npos);
    // middle 中的 local r 应是 int64_t（由 inner_0 的 T_INT 返回值注入）。
    ASSERT_NE(code.find("int64_t r ="), std::string::npos);
    // outer 因 middle 返回 T_INT 而也生成原生整数返回。
    ASSERT_NE(code.find("int64_t flua_fn_outer_0(int64_t n)"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_callee_return_propagates_in_local.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "outer", ret, 5);
        ASSERT_EQ(ret, 11);// inner(5)=10, middle(5)=11
        Call(s, type, "outer", ret, 3);
        ASSERT_EQ(ret, 7);// inner(3)=6, middle(3)=7
        Call(s, type, "outer", ret, -1);
        ASSERT_EQ(ret, 0);// n <= 0 path in middle
        double dret = 0.0;
        Call(s, type, "outer", dret, 2.5);
        ASSERT_DOUBLE_EQ(dret, 6.0);// inner(2.5)=5.0, middle(2.5)=6.0
    });
}

// 文件级整数常量 OFFSET = 10 与数学参数 n 共同参与 n + OFFSET。
// RunTrialInference 注入 OFFSET=T_INT，使 n+OFFSET 从 T_DYNAMIC 提升为 T_INT，
// 触发算术改善，n 被识别为数学参数。
// add_offset(5) == 15, add_offset(20) == 30.
TEST(infer, test_global_const_spec) {
    const auto code = InferGetCCode("./infer/test_global_const_spec.lua");
    // OFFSET 应生成 static const int64_t。
    ASSERT_NE(code.find("static const int64_t OFFSET = 10;"), std::string::npos);
    // n 应成为数学参数，生成 int64_t 特化版本。
    ASSERT_NE(code.find("add_offset_0(int64_t n)"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_global_const_spec.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "add_offset", ret, 5);
        ASSERT_EQ(ret, 15);
        Call(s, type, "add_offset", ret, 20);
        ASSERT_EQ(ret, 30);
        double dret = 0.0;
        Call(s, type, "add_offset", dret, 1.5);
        ASSERT_NEAR(dret, 11.5, 1e-9);
    });
}

// Coverage tests: exercise previously-uncovered code paths in type_inferencer.cpp

// 表字段访问（kSquare var）作为右值表达式。
// InferVar line 476: 对非简单 var（kSquare）调用 InferNode(pe)（prefixexp 非 null）。
// test(5) == t[1] + 5 == 10 + 5 == 15.
// Table subscript access t[1] is T_DYNAMIC → t[1]+n is T_DYNAMIC → n is not a math param.
// test(5) == 15.
TEST(infer, test_table_field_expr) {
    const auto code = InferGetCCode("./infer/test_table_field_expr.lua");
    // Table subscript is dynamic, so test is not specialized.
    ASSERT_EQ(code.find("test_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("CVar flua_fn_test(VarClosure *_CL, CVar n)"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_table_field_expr.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5);
        ASSERT_EQ(ret, 15);
    });
}

// if-elseif 结构中 elseif 块不包含 return。
// AllPathsReturn: 检查 elseif 块时发现无 return，立即返回 false。
// n * 2 使 n 成为数学参数，生成 int/double 特化版本。
// test(15) == 30 (if 分支), test(3) == 3 (else 分支).
TEST(infer, test_elseif_no_return) {
    const auto code = InferGetCCode("./infer/test_elseif_no_return.lua");
    // n * 2 triggers math param specialization.
    ASSERT_NE(code.find("test_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("test_1(double n)"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_elseif_no_return.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 15);
        ASSERT_EQ(ret, 30);
        Call(s, type, "test", ret, 3);
        ASSERT_EQ(ret, 3);
    });
}

// 数学参数函数体中包含 for-in 循环。
// CollectReturnExps: ForIn 语句由 switch 分支处理，递归进入循环体。
// test(10) == 20.
TEST(infer, test_for_in_math) {
    const auto code = InferGetCCode("./infer/test_for_in_math.lua");
    // n * 2 触发数学参数特化。
    ASSERT_NE(code.find("test_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("test_1(double n)"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_for_in_math.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 10);
        ASSERT_EQ(ret, 20);
    });
}

// AllPathsReturn 边界路径：
// test_no_else: if-elseif 无 else（ElseBlock()==null）→ AllPathsReturn false。
// test_empty_else: else 分支为空 block → block->Stmts().empty() → AllPathsReturn false。
// 两个函数均有 n * 2，生成 int/double 特化版本。
TEST(infer, test_allpaths_return) {
    const auto code = InferGetCCode("./infer/test_allpaths_return.lua");
    // Both functions have n * 2 → math param specialization.
    ASSERT_NE(code.find("test_no_else_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("test_empty_else_0(int64_t n)"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_allpaths_return.lua", {.debug_mode = debug_mode});
        int ret = 0;
        // test_no_else: n=15 > 10 → returns 30; n=7 > 5 → returns 8; n=1 → returns nil (0 in C)
        Call(s, type, "test_no_else", ret, 15);
        ASSERT_EQ(ret, 30);
        // test_empty_else: n=15 > 10 → returns 30; n=1 → returns nil (0 in C)
        Call(s, type, "test_empty_else", ret, 15);
        ASSERT_EQ(ret, 30);
    });
}

// HasForLoopTypeChange: for 循环变量在 all_int 试推断中因函数调用赋值而变为 T_DYNAMIC。
// n * 2 使 n 成为数学参数；循环变量 i 因 i = getVal() 退化为动态类型。
// test(5) == 10.
TEST(infer, test_forloop_dynamic) {
    const auto code = InferGetCCode("./infer/test_forloop_dynamic.lua");
    // n * 2 triggers math param specialization.
    ASSERT_NE(code.find("test_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("test_1(double n)"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_forloop_dynamic.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5);
        ASSERT_EQ(ret, 10);
    });
}

// HasForLoopTypeChange: for 循环上界为函数调用 mul2(n)，在不含返回类型提示的试推断中
// 返回 T_DYNAMIC，导致循环变量在 typed_map 中为 T_DYNAMIC（非数值）。
// HasForLoopTypeChange 的 !IsNumericInferredType 早返回路径（第 788 行）在此被命中。
// HasMathCallImprovement 通过检测 mul2(n) 的实参类型改善，使 iter 被识别为数学函数。
// 经 InferSpecializationReturnTypes 注入返回类型提示后，mul2_0 返回 int64_t，
// 循环变量在精确快照中升格为 T_INT，整数特化路径使用原生 int64_t for 循环。
// test(5) == 1+2+...+10 == 55, test(3) == 1+2+...+6 == 21.
TEST(infer, test_spec_for_dynamic_bound) {
    const auto code = InferGetCCode("./infer/test_spec_for_dynamic_bound.lua");
    // mul2, iter, and test must all be specialised.
    ASSERT_NE(code.find("int64_t flua_fn_mul2_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("int64_t flua_fn_iter_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("int64_t flua_fn_test_0(int64_t n)"), std::string::npos);
    // With return-type hints, the for loop in iter_0 becomes native int.
    ASSERT_NE(code.find("int64_t flua_for_ctrl_"), std::string::npos);
    // sum must be declared as int64_t in the int specialisation.
    ASSERT_NE(code.find("int64_t sum = 0"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_for_dynamic_bound.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5);
        ASSERT_EQ(ret, 55);// 1+2+...+10
        Call(s, type, "test", ret, 3);
        ASSERT_EQ(ret, 21);// 1+2+...+6
        double dret = 0.0;
        Call(s, type, "test", dret, 2.5);
        ASSERT_DOUBLE_EQ(dret, 15.0);// mul2(2.5)=5.0, 1+2+3+4+5=15
    });
}

// ParamAffectsArithmetic (degradation mode) must treat for-loop node type
// mismatches as degradation, not only compare-to-T_DYNAMIC.
// Here n changes from int (all_int, pinned) to float (without_n) via assignment,
// so the loop node changes from typed-int to typed-float.
TEST(infer, test_spec_forloop_int_float_degrade) {
    const auto code = InferGetCCode("./infer/test_spec_forloop_int_float_degrade.lua");
    // n and m must both be detected as math params.
    // n is reassigned to 1.5, so the int-entry clones take n via __fl_param_n into a double slot.
    ASSERT_NE(code.find("test_0_0(int64_t __fl_param_n, int64_t m)"), std::string::npos);
    ASSERT_NE(code.find("double n = (double)__fl_param_n;"), std::string::npos);
    ASSERT_NE(code.find("test_1_1(double n, double m)"), std::string::npos);
    ASSERT_NE(code.find("int64_t flua_for_ctrl_"), std::string::npos);
    ASSERT_NE(code.find("FlForLimitToInt("), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_forloop_int_float_degrade.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 3, 9);
        ASSERT_EQ(ret, 9);
        double dret = 0.0;
        Call(s, type, "test", dret, 3.0, 9.5);
        ASSERT_DOUBLE_EQ(dret, 9.5);
    });
}

// Bug 1: InferBlock post-processing must not pollute trial inference snapshots.
// A degraded local init (y = n*2, then y = "override") should not prevent
// math param discovery for n. The function should still be specialized.
TEST(infer, test_postprocess_no_pollute) {
    const auto code = InferGetCCode("./infer/test_postprocess_no_pollute.lua");
    // n should be recognized as a math param → specialized versions should exist.
    ASSERT_NE(code.find("test_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("test_1(double n)"), std::string::npos);
    // Native arithmetic in specialized versions.
    ASSERT_NE(code.find("((n) * (2))"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_postprocess_no_pollute.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5);
        ASSERT_EQ(ret, 10);
        double dret = 0.0;
        Call(s, type, "test", dret, 2.5);
        ASSERT_DOUBLE_EQ(dret, 5.0);
    });
}

// Bug 2: Bitwise operations should accept T_FLOAT operands (Lua 5.4 auto-converts).
// When one operand is T_FLOAT and the other is T_INT, bitwise result should be T_INT.
TEST(infer, test_bitwise_float_operand) {
    const auto code = InferGetCCode("./infer/test_bitwise_float_operand.lua");
    // Both params should be math params (used in bitwise arithmetic).
    ASSERT_NE(code.find("test_0_0(int64_t a, int64_t b)"), std::string::npos);
    // Float specialization: b is double but bitwise still produces int64_t.
    ASSERT_NE(code.find("test_0_1(int64_t a, double b)"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_bitwise_float_operand.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 7, 3);
        ASSERT_EQ(ret, 3);// 7 & 3 = 3
        // Float operands: Lua auto-converts to int for bitwise.
        Call(s, type, "test", ret, 7, 3.0);
        ASSERT_EQ(ret, 3);
    });
}

// Bug 3: `or` operator with numeric left operand should always return left_type.
// Numbers (including 0) are truthy in Lua, so `n or x` always returns n.
TEST(infer, test_or_left_numeric) {
    const auto code = InferGetCCode("./infer/test_or_left_numeric.lua");
    // n should be a math param because `n or 0` preserves numeric type
    // (left_type flows through), and `x + 1` is arithmetic.
    ASSERT_NE(code.find("test_0(int64_t n)"), std::string::npos);
    // Native integer addition in specialization.
    ASSERT_NE(code.find(") + (1))"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_or_left_numeric.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5);
        ASSERT_EQ(ret, 6);// (5 or 0) + 1 = 6
        Call(s, type, "test", ret, 0);
        ASSERT_EQ(ret, 1);// (0 or 0) + 1 = 1 (0 is truthy in Lua!)
    });
}

// Bug 4: Math param discovery order dependency.
// outer() calls inner(). If outer is processed before inner, without multi-pass
// iteration outer's params wouldn't be detected as math params.
TEST(infer, test_discovery_order) {
    const auto code = InferGetCCode("./infer/test_discovery_order.lua");
    // Both functions should be specialized.
    ASSERT_NE(code.find("inner_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("outer_0(int64_t n)"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_discovery_order.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "outer", ret, 3);
        ASSERT_EQ(ret, 7);// inner(3) + 1 = 6 + 1 = 7
        Call(s, type, "inner", ret, 5);
        ASSERT_EQ(ret, 10);// 5 + 5 = 10
    });
}

// ===========================================================================
// Tests for native fast paths (unary ops, comparisons, table access)
// ===========================================================================

// Native unary minus in specialized function: CompileUnop generates -(n)
// directly when operand is T_INT.
TEST(infer, test_native_unary_minus_standalone) {
    const auto code = InferGetCCode("./infer/test_native_unary_minus_standalone.lua");
    // Should produce native negation expression in specialized body.
    ASSERT_NE(code.find("-("), std::string::npos);
    // Should be specialized (n*2 makes n a math param).
    ASSERT_NE(code.find("test_0(int64_t n)"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_native_unary_minus_standalone.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 10);
        ASSERT_EQ(ret, 10);// -10 + 10*2 = -10 + 20 = 10
        Call(s, type, "test", ret, -3);
        ASSERT_EQ(ret, -3);// -(-3) + (-3)*2 = 3 + (-6) = -3
    });
}

// Native bitwise NOT in specialized function: CompileUnop generates ~(n)
// directly when operand is T_INT.
TEST(infer, test_native_unary_bitnot) {
    const auto code = InferGetCCode("./infer/test_native_unary_bitnot.lua");
    // Should produce native bitwise not expression.
    ASSERT_NE(code.find("~("), std::string::npos);
    // Should be specialized.
    ASSERT_NE(code.find("test_0(int64_t n)"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_native_unary_bitnot.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 0);
        ASSERT_EQ(ret, -1);// ~0 + 0*2 = -1 + 0 = -1
        Call(s, type, "test", ret, 1);
        ASSERT_EQ(ret, 0);// ~1 + 1*2 = -2 + 2 = 0
    });
}

// Native comparison == in expression context with SET_BOOL fast path.
TEST(infer, test_native_cmp_expr_eq) {
    const auto code = InferGetCCode("./infer/test_native_cmp_expr_eq.lua");
    // helper should be specialized (n*2).
    ASSERT_NE(code.find("helper_0(int64_t n)"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_native_cmp_expr_eq.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5);
        ASSERT_EQ(ret, 1);// helper(5)==10 -> true
        Call(s, type, "test", ret, 3);
        ASSERT_EQ(ret, 0);// helper(3)==10 -> false
    });
}

// Native comparison < in expression context with SET_BOOL fast path.
TEST(infer, test_native_cmp_expr_lt) {
    const auto code = InferGetCCode("./infer/test_native_cmp_expr_lt.lua");
    // Should be specialized (n*2).
    ASSERT_NE(code.find("test_0(int64_t n)"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_native_cmp_expr_lt.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 3);
        ASSERT_EQ(ret, 1);// 6 < 10 -> true
        Call(s, type, "test", ret, 7);
        ASSERT_EQ(ret, 0);// 14 < 10 -> false
    });
}

// Table constructor uses FlSetTableInt for sequential integer keys and
// FlSetTableStrId for named fields.
TEST(infer, test_table_constructor_fast_path) {
    const auto code = InferGetCCode("./infer/test_table_constructor_fast_path.lua");
    // Should use FlSetTableInt for sequential elements.
    ASSERT_NE(code.find("FlSetTableInt("), std::string::npos);
    // Should use FlSetTableStrId for named field 'x'.
    ASSERT_NE(code.find("FlSetTableStrId("), std::string::npos);
    // Should NOT use generic FlSetTable for these fields.
    ASSERT_EQ(code.find("FlSetTable("), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_table_constructor_fast_path.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 120);// t[2] + t.x = 20 + 100
    });
}

// Table dot access uses FlGetTableStrId fast path.
TEST(infer, test_table_dot_access_fast_path) {
    const auto code = InferGetCCode("./infer/test_table_dot_access_fast_path.lua");
    // Should use either FlGetTableStrId or spec fast path for t.a and t.b reads.
    ASSERT_TRUE(code.find("FlGetTableStrId(") != std::string::npos || code.find("FlNewTableSpec(") != std::string::npos);
    // Should NOT use FlGetTable for dot access.
    ASSERT_EQ(code.find("FlGetTable("), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_table_dot_access_fast_path.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 30);// t.a + t.b = 10 + 20
    });
}

// Table bracket access with string literal uses FlGetTableStrId fast path.
TEST(infer, test_table_bracket_string_fast_path) {
    const auto code = InferGetCCode("./infer/test_table_bracket_string_fast_path.lua");
    // Should use either FlGetTableStrId or spec fast path for t["hello"] and t["world"] reads.
    ASSERT_TRUE(code.find("FlGetTableStrId(") != std::string::npos || code.find("FlNewTableSpec(") != std::string::npos);
    // Should NOT use FlGetTable for string literal bracket access.
    ASSERT_EQ(code.find("FlGetTable("), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_table_bracket_string_fast_path.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 100);// t["hello"] + t["world"] = 42 + 58
    });
}

// Table dot assignment uses FlSetTableStrId fast path via FAKELUA_SET_TABLE.
TEST(infer, test_table_assign_dot_fast_path) {
    const auto code = InferGetCCode("./infer/test_table_assign_dot_fast_path.lua");
    // Assignments t.x = 100, t.y = 200 should use FlSetTableStrId.
    ASSERT_NE(code.find("FlSetTableStrId("), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_table_assign_dot_fast_path.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 300);// t.x + t.y = 100 + 200
    });
}

// 比较表达式结果（T_DYNAMIC）作为数学函数参数时，走动态调用路径。
// 覆盖 InferNumericBinopResultType 中比较运算符（kLess 等）的分支。
TEST(infer, test_spec_compare_arg_dynamic) {
    const auto code = InferGetCCode("./infer/test_spec_compare_arg_dynamic.lua");
    // add IS a math-param function (n + 0 creates arithmetic).
    ASSERT_NE(code.find("add_0(int64_t n)"), std::string::npos);
    // test should NOT pass specialized args to add since a < b is T_DYNAMIC.
    // The entry function test should exist.
    ASSERT_NE(code.find("CVar flua_fn_test(VarClosure *_CL, CVar a, CVar b)"), std::string::npos);
}

// 除法表达式（a / b）中操作数为数学参数时，InferNumericBinopResultType 返回 T_FLOAT。
// 覆盖 InferNumericBinopResultType 中 kSlash/kPow 的分支。
TEST(infer, test_spec_div_arg_float) {
    const auto code = InferGetCCode("./infer/test_spec_div_arg_float.lua");
    // add IS a math-param function (n + 0 creates arithmetic).
    ASSERT_NE(code.find("add_0(int64_t n)"), std::string::npos);
    // test IS also a math-param function (a + 0, b + 0 create arithmetic).
    ASSERT_NE(code.find("test_0_0(int64_t a, int64_t b)"), std::string::npos);
    // Inside test_0_0, the division a / b result is T_FLOAT, so add_1 (double) is called.
    ASSERT_NE(code.find("add_1("), std::string::npos);
}

// 位运算表达式（n & 1）中操作数为数学参数时，InferNumericBinopResultType 返回 T_INT。
// 覆盖 InferNumericBinopResultType 中位运算符（kBitAnd 等）的分支。
TEST(infer, test_spec_bitwise_arg_int) {
    const auto code = InferGetCCode("./infer/test_spec_bitwise_arg_int.lua");
    // add IS a math-param function (n + 0 creates arithmetic).
    ASSERT_NE(code.find("add_0(int64_t n)"), std::string::npos);
    // test IS also a math-param function (n + 0 creates arithmetic).
    ASSERT_NE(code.find("test_0(int64_t n)"), std::string::npos);
    // Inside test_0, the bitwise n & 1 result is T_INT, so add_0 is called with int.
    ASSERT_NE(code.find("add_0("), std::string::npos);
}

// and 表达式中两侧操作数均为数学参数时，InferNumericBinopResultType(kAnd) 返回 right_type。
// 覆盖 InferNumericBinopResultType 中 kAnd 的分支。
TEST(infer, test_spec_and_arg_type) {
    const auto code = InferGetCCode("./infer/test_spec_and_arg_type.lua");
    // add IS a math-param function.
    ASSERT_NE(code.find("add_0(int64_t n)"), std::string::npos);
    // test IS also a math-param function (a + 0, b + 0 create arithmetic).
    ASSERT_NE(code.find("test_0_0(int64_t a, int64_t b)"), std::string::npos);
    // Inside specialized test, `a and b` result is T_INT, so add_0 is called.
    ASSERT_NE(code.find("add_0("), std::string::npos);
}

// or 表达式中两侧操作数均为数学参数时，InferNumericBinopResultType(kOr) 返回 left_type。
// 覆盖 InferNumericBinopResultType 中 kOr 的分支。
TEST(infer, test_spec_or_arg_type) {
    const auto code = InferGetCCode("./infer/test_spec_or_arg_type.lua");
    // add IS a math-param function.
    ASSERT_NE(code.find("add_0(int64_t n)"), std::string::npos);
    // test IS also a math-param function (a + 0, b + 0 create arithmetic).
    ASSERT_NE(code.find("test_0_0(int64_t a, int64_t b)"), std::string::npos);
    // Inside specialized test, `a or b` result is T_INT, so add_0 is called.
    ASSERT_NE(code.find("add_0("), std::string::npos);
}

// 连接表达式（n .. n）中操作数为数学参数时，InferNumericBinopResultType 返回 T_DYNAMIC。
// 覆盖 InferNumericBinopResultType 中 kConcat 的最终 return T_DYNAMIC 分支。
TEST(infer, test_spec_concat_arg_dynamic) {
    const auto code = InferGetCCode("./infer/test_spec_concat_arg_dynamic.lua");
    // add IS a math-param function (n + 0 creates arithmetic).
    ASSERT_NE(code.find("add_0(int64_t n)"), std::string::npos);
    // test IS also a math-param function (n + 0 creates arithmetic).
    ASSERT_NE(code.find("test_0(int64_t n)"), std::string::npos);
    // Inside test_0, the concat n .. n should call add dynamically (not add_0).
    // The concat result is T_DYNAMIC, so specialization call is not possible.
    ASSERT_NE(code.find("OpConcat("), std::string::npos);
}

TEST(infer, test_spec_direct_access) {
    const auto code = InferGetCCode("./infer/test_spec_direct_access.lua");
    // 确保直接利用指针解引用读取字段，不再包含 FlGetTableStrId
    ASSERT_EQ(code.find("FlGetTableStrId("), std::string::npos);
    // 确保使用的是精简的 FL_SPEC 宏形式
    ASSERT_TRUE(code.find("->spec)->") != std::string::npos || code.find("FL_SPEC_INT(") != std::string::npos || code.find("FL_SPEC_FLOAT(") != std::string::npos);
    // 确保写入时使用的是精简的 FL_SET_SPEC 宏指针偏移形式
    ASSERT_NE(code.find("->spec_vals["), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_direct_access.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_direct", ret);
        ASSERT_EQ(ret, 120);
    });
}

// 三元表达式（(n > 0) and 1 or 2）优化测试。
// 校验生成的 C 代码用 if/else 只执行选中的一侧，且 JIT 运行结果正确。
TEST(infer, test_spec_ternary) {
    const auto code = InferGetCCode("./infer/test_spec_ternary.lua");
    // test_0 必须被生成。数值三元编译成 if/else，避免 C 三元在求值参数时把两侧都执行。
    ASSERT_NE(code.find("int64_t flua_fn_test_0(int64_t n)"), std::string::npos);
    ASSERT_NE(code.find("if (((n) > (0))) {\n        flua_ternary_0 = 1;\n    } else {\n        flua_ternary_0 = 2;\n    }"), std::string::npos);
    ASSERT_EQ(code.find("? 1 : 2"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_ternary.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5);
        ASSERT_EQ(ret, 1);
        Call(s, type, "test", ret, -5);
        ASSERT_EQ(ret, 2);
    });
}

TEST(infer, test_math_spec_9params) {
    const auto code = InferGetCCode("./infer/test_math_spec_9params.lua");
    // Should NOT have specialized variants.
    ASSERT_EQ(code.find("test_math_spec_9params_0"), std::string::npos);
    // Entry function with CVar params.
    ASSERT_NE(code.find("CVar flua_fn_test_math_spec_9params(VarClosure *_CL, CVar p1, CVar p2, CVar p3, CVar p4, CVar p5, CVar p6, CVar p7, CVar p8, CVar p9)"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_math_spec_9params.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_math_spec_9params", ret, 1, 2, 3, 4, 5, 6, 7, 8, 9);
        ASSERT_EQ(ret, 45);
    });
}

TEST(infer, test_math_spec_mixed) {
    const auto code = InferGetCCode("./infer/test_math_spec_mixed.lua");
    // Verify that the fully specialized version is generated.
    // The name pattern suffix starts with _0_0_0_0_0_0_0_0 for 8 parameters.
    ASSERT_NE(code.find("test_math_spec_mixed_0_0_0_0_0_0_0_0("), std::string::npos);
    // The entry function should take all 10 CVar parameters.
    ASSERT_NE(code.find("CVar flua_fn_test_math_spec_mixed(VarClosure *_CL, CVar p1, CVar p2, CVar p3, CVar p4, CVar p5, CVar p6, CVar p7, CVar p8, CVar p9, CVar p10)"), std::string::npos);
    // Verify that specialized functions have correct parameter types:
    // p1 and p10 are CVar, while p2..p9 are int64_t/double depending on the specialization.
    ASSERT_NE(code.find("int64_t flua_fn_test_math_spec_mixed_0_0_0_0_0_0_0_0(CVar p1, int64_t p2, int64_t p3, int64_t p4, int64_t p5, int64_t p6, "
                        "int64_t p7, int64_t p8, int64_t p9, CVar p10)"),
              std::string::npos);
    ASSERT_NE(code.find("double flua_fn_test_math_spec_mixed_1_0_0_0_0_0_0_0(CVar p1, double p2, int64_t p3, int64_t p4, int64_t p5, int64_t p6, "
                        "int64_t p7, int64_t p8, int64_t p9, CVar p10)"),
              std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_math_spec_mixed.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_math_spec_mixed", ret, 5, 1, 1, 1, 1, 1, 1, 1, 1, 5);
        ASSERT_EQ(ret, 8);
        Call(s, type, "test_math_spec_mixed", ret, 5, 1, 1, 1, 1, 1, 1, 1, 1, 6);
        ASSERT_EQ(ret, 9);
    });
}

TEST(infer, test_global_table_spec) {
    const auto code = InferGetCCode("./infer/test_global_table_spec.lua");
    // Global table should also be specialized
    ASSERT_NE(code.find("FlNewTableSpec("), std::string::npos);
    ASSERT_NE(code.find("->spec)->"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_global_table_spec.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_global_spec", ret);
        ASSERT_EQ(ret, 30);
    });
}

// Regression: file-scope "local a, b = func()" has names.size(2) != exps(1), so it
// takes the else-branch of PreprocessGlobalInitializers (L449-470). The whole
// "a, b = func()" must be promoted into __fakelua_init() KEEPING the func() call.
// Previously a shared explist pointer caused the func() to be overwritten with nil.
TEST(infer, test_global_init_multi_names_funcall) {
    const auto code = InferGetCCode("./infer/test_global_init_multi_names_funcall.lua");
    // The init function must actually call func() rather than assigning nil to both.
    ASSERT_NE(code.find("= flua_fn_func(0);"), std::string::npos);
    ASSERT_EQ(code.find("a = kNil;"), std::string::npos);
    ASSERT_EQ(code.find("b = kNil;"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_global_init_multi_names_funcall.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 30);
    });
}

TEST(infer, test_spec_basic) {
    const auto code = InferGetCCode("./infer/test_spec_basic.lua");
    ASSERT_NE(code.find("FlNewTableSpec("), std::string::npos);
    ASSERT_NE(code.find("FlGetTableStrId_"), std::string::npos);
    ASSERT_NE(code.find("FlGetTableStrId_"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_basic.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_basic", ret);
        ASSERT_EQ(ret, 119);
    });
}

TEST(infer, test_spec_single_field) {
    const auto code = InferGetCCode("./infer/test_spec_single_field.lua");
    ASSERT_NE(code.find("FlNewTableSpec("), std::string::npos);
    ASSERT_NE(code.find("FlGetTableStrId_"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_single_field.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_single", ret);
        ASSERT_EQ(ret, 42);
    });
}

TEST(infer, test_spec_write_multi) {
    const auto code = InferGetCCode("./infer/test_spec_write_multi.lua");
    ASSERT_NE(code.find("FlNewTableSpec("), std::string::npos);
    // 初始化写入走 FlSetTableStrId，特化字段属性赋值优化为走 FL_SET_SPEC*
    int count_id = 0;
    int count_set_spec = 0;
    std::string::size_type pos = 0;
    while ((pos = code.find("FlSetTableStrId(", pos)) != std::string::npos) {
        count_id++;
        pos++;
    }
    pos = 0;
    while ((pos = code.find("->spec_vals[", pos)) != std::string::npos) {
        count_set_spec++;
        pos++;
    }
    pos = 0;
    while ((pos = code.find("FL_SET_SPEC_INT(", pos)) != std::string::npos) {
        count_set_spec++;
        pos++;
    }
    pos = 0;
    while ((pos = code.find("FL_SET_SPEC_FLOAT(", pos)) != std::string::npos) {
        count_set_spec++;
        pos++;
    }
    pos = 0;
    while ((pos = code.find("FL_SET_SPEC_CVAR(", pos)) != std::string::npos) {
        count_set_spec++;
        pos++;
    }
    ASSERT_GE(count_id, 3);      // 初始化 3 次
    ASSERT_GE(count_set_spec, 3);// 写属性 3 次

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_write_multi.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_write_multi", ret);
        ASSERT_EQ(ret, 60);
    });
}

TEST(infer, test_spec_pairs) {
    const auto code = InferGetCCode("./infer/test_spec_pairs.lua");
    ASSERT_NE(code.find("FlNewTableSpec("), std::string::npos);
    // pairs 遍历走 GET_TABLE_ENTRY（hash），初始化时双写保证 hash 有数据
    ASSERT_NE(code.find("FlGetTableEntry("), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_pairs.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_pairs", ret);
        ASSERT_EQ(ret, 120);
    });
}

TEST(infer, test_spec_dynamic_write) {
    const auto code = InferGetCCode("./infer/test_spec_dynamic_write.lua");
    ASSERT_NE(code.find("FlNewTableSpec("), std::string::npos);
    // 确保使用了 FL_SPEC 宏来直连访问属性
    ASSERT_TRUE(code.find("->spec)->") != std::string::npos || code.find("FL_SPEC_INT(") != std::string::npos || code.find("FL_SPEC_FLOAT(") != std::string::npos);
    // x 走 FlGetTableStrId_xxxx (通过特化)
    ASSERT_NE(code.find("FlGetTableStrId_"), std::string::npos);
    // y 走普通 FlGetTableStrId (非特化)
    ASSERT_NE(code.find("FlGetTableStrId("), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_dynamic_write.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_dynamic_write", ret);
        ASSERT_EQ(ret, 3);
    });
}

TEST(infer, test_spec_dynamic_key) {
    const auto code = InferGetCCode("./infer/test_spec_dynamic_key.lua");
    ASSERT_NE(code.find("FlNewTableSpec("), std::string::npos);
    // 动态 key 写入走 FlSetTable（非 FlSetTableStrId）
    ASSERT_NE(code.find("FlSetTable("), std::string::npos);
    // 读取 x 走 FlGetTableStrId
    ASSERT_NE(code.find("FlGetTableStrId_"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_dynamic_key.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_dynamic", ret, std::string("z"), 99);
        ASSERT_EQ(ret, 10);
    });
}

TEST(infer, test_spec_func_param) {
    const auto code = InferGetCCode("./infer/test_spec_func_param.lua");
    ASSERT_NE(code.find("FlNewTableSpec("), std::string::npos);
    // 参数动态访问走 FlGetTable（非 FlGetTableStrId）
    ASSERT_NE(code.find("FlGetTable("), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_func_param.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_func_param", ret, std::string("a"));
        ASSERT_EQ(ret, 1);
        Call(s, type, "test_func_param", ret, std::string("b"));
        ASSERT_EQ(ret, 2);
    });
}

TEST(infer, test_spec_multi_tables) {
    const auto code = InferGetCCode("./infer/test_spec_multi_tables.lua");
    // 两个 table 各自特化
    int spec_count = 0;
    std::string::size_type pos = 0;
    while ((pos = code.find("FlNewTableSpec(", pos)) != std::string::npos) {
        spec_count++;
        pos++;
    }
    ASSERT_EQ(spec_count, 2);
    // 确保使用了 FL_SPEC 宏来直连访问属性
    ASSERT_TRUE(code.find("->spec)->") != std::string::npos || code.find("FL_SPEC_INT(") != std::string::npos || code.find("FL_SPEC_FLOAT(") != std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_multi_tables.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_multi", ret);
        ASSERT_EQ(ret, 30);
    });
}

TEST(infer, test_spec_nested) {
    const auto code = InferGetCCode("./infer/test_spec_nested.lua");
    // 外层和内层 table 都会被特化（全是 kObject 字段）
    int spec_count = 0;
    std::string::size_type pos = 0;
    while ((pos = code.find("FlNewTableSpec(", pos)) != std::string::npos) {
        spec_count++;
        pos++;
    }
    ASSERT_EQ(spec_count, 2);
    // 外层访问使用了 FL_SPEC
    ASSERT_TRUE(code.find("->spec)->") != std::string::npos || code.find("FL_SPEC_INT(") != std::string::npos || code.find("FL_SPEC_FLOAT(") != std::string::npos);
    // 内层读取走 FlGetTableStrId（通过外层 spec_get fallback）
    ASSERT_NE(code.find("FlGetTableStrId_"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_nested.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_nested", ret);
        ASSERT_EQ(ret, 5);
    });
}

TEST(infer, test_table_spec_dynamic_key) {
    const auto code = InferGetCCode("./infer/test_table_spec_dynamic_key.lua");
    // 因为是 { x = 10, y = 20 }，它仍会被特化构造
    ASSERT_NE(code.find("FlNewTableSpec("), std::string::npos);
    // 但动态 key "t[k]" 会退化，不能产生 FL_SPEC 或 FL_SET_SPEC
    ASSERT_EQ(code.find("->spec)->"), std::string::npos);
    ASSERT_NE(code.find("FlGetTable("), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_table_spec_dynamic_key.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_dynamic_key", ret);
        ASSERT_EQ(ret, 10);
    });
}

TEST(infer, test_table_spec_empty) {
    const auto code = InferGetCCode("./infer/test_table_spec_empty.lua");
    // 空 table 构造，不开启特化
    ASSERT_EQ(code.find("FlNewTableSpec("), std::string::npos);
    ASSERT_EQ(code.find("->spec)->"), std::string::npos);
    ASSERT_EQ(code.find("->spec_vals["), std::string::npos);
    // 应退化到普通的 table 读写接口
    ASSERT_NE(code.find("FlSetTableStrId("), std::string::npos);
    ASSERT_NE(code.find("FlGetTableStrId("), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_table_spec_empty.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_empty", ret);
        ASSERT_EQ(ret, 10);
    });
}

TEST(infer, test_table_spec_mixed) {
    const auto code = InferGetCCode("./infer/test_table_spec_mixed.lua");
    // 含有数组索引字段，开启特化
    ASSERT_NE(code.find("FlNewTableSpec("), std::string::npos);
    ASSERT_TRUE(code.find("->spec)->") != std::string::npos || code.find("FL_SPEC_INT(") != std::string::npos || code.find("FL_SPEC_FLOAT(") != std::string::npos);
    ASSERT_EQ(code.find("FlGetTableStrId("), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_table_spec_mixed.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_mixed", ret);
        ASSERT_EQ(ret, 200);
    });
}

TEST(infer, test_table_spec_undefined_field) {
    const auto code = InferGetCCode("./infer/test_table_spec_undefined_field.lua");
    // table 本身只有 x = 10，能特化
    ASSERT_NE(code.find("FlNewTableSpec("), std::string::npos);
    // 读取已定义属性 x 使用特化偏移
    ASSERT_TRUE(code.find("->spec)->") != std::string::npos || code.find("FL_SPEC_INT(") != std::string::npos || code.find("FL_SPEC_FLOAT(") != std::string::npos);
    // 写入/读取未定义的 y 字段时退化
    ASSERT_NE(code.find("FlSetTableStrId("), std::string::npos);
    ASSERT_NE(code.find("FlGetTableStrId("), std::string::npos);
    // 且绝对不会有针对 y 的特化读写。selfhost 的记录代码包含 spec 访问器定义，其中已定义字段 x
    // 的 setter 会同步 spec_vals；因此检查不存在 y 的特化字段，而不是任何 spec_vals 写入。
    ASSERT_EQ(code.find("_s_y"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_table_spec_undefined_field.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_undefined_field", ret);
        ASSERT_EQ(ret, 30);
    });
}

TEST(infer, test_table_spec_control_flow) {
    const auto code = InferGetCCode("./infer/test_table_spec_control_flow.lua");
    // 两个分支都会特化构造 table，因此有 SET_TABLE_SPEC
    ASSERT_NE(code.find("FlNewTableSpec("), std::string::npos);
    // Phase 2: 两分支的 {x=10} / {y=20} 合并为统一结构体 {x?,y?}，
    // 汇合后 t.x 走 FL_SPEC 偏移读（缺失字段读出 nil CVar，由 nil 初始化保证）。
    ASSERT_NE(code.find("->spec)->"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_table_spec_control_flow.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_control_flow", ret, 1);
        ASSERT_EQ(ret, 10);
        Call(s, type, "test_control_flow", ret, 0);
        ASSERT_EQ(ret, 0);
    });
}

TEST(infer, test_table_spec_if_else_soundness) {
    // Phase 2: if-else 两分支构造不同 shape 的 table 赋给同一变量，
    // 汇合后两 constructor 统一到合并结构体 {x?,y?}，a.x / a.y 走 FL_SPEC 偏移读。
    // 缺失字段在 emit 时显式 nil 初始化（temp allocator 不清零），保证读到 nil CVar。
    // 详见 test_table_spec_if_else_soundness.lua。
    const auto code = InferGetCCode("./infer/test_table_spec_if_else_soundness.lua");
    // 分支内构造 table 仍会特化（SET_TABLE_SPEC 出现在分支内部）
    ASSERT_NE(code.find("FlNewTableSpec("), std::string::npos);
    // 汇合后 a.x / a.y 访问走 FL_SPEC 偏移读
    ASSERT_NE(code.find("->spec)->"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_table_spec_if_else_soundness.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        // cond=1: a={x=10}, a.x=10, a.y=nil→0, return 10
        Call(s, type, "test_if_else_soundness", ret, 1);
        ASSERT_EQ(ret, 10);
        // cond=0: a={y=11}, a.x=nil→0, a.y=11, return 11
        Call(s, type, "test_if_else_soundness", ret, 0);
        ASSERT_EQ(ret, 11);
    });
}

TEST(infer, test_table_spec_if_else_diff_key) {
    // if-else 两分支构造不同 key 的 table 赋给同一变量（exact user scenario）。
    // 汇合后两 constructor 统一到合并结构体 {a?,b?}，a.a / a.b 走 FL_SPEC 偏移读。
    // 缺失字段在 emit 时显式 nil 初始化（temp allocator 不清零），保证读到 nil CVar。
    // 详见 test_table_spec_if_else_diff_key.lua。
    const auto code = InferGetCCode("./infer/test_table_spec_if_else_diff_key.lua");
    // 分支内构造 table 仍会特化（SET_TABLE_SPEC 出现在分支内部）
    ASSERT_NE(code.find("FlNewTableSpec("), std::string::npos);
    // 汇合后 a.a / a.b 访问走 FL_SPEC 偏移读（合并布局 {a,b}）
    ASSERT_NE(code.find("->spec)->"), std::string::npos);
    // 汇合点应同时存在对字段 a (idx 0) 和字段 b (idx 1) 的偏移写入，
    // 证明合并布局含两个 spec 字段，且均走 FL_SET_SPEC 路径。
    ASSERT_NE(code.find("->spec_vals["), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_table_spec_if_else_diff_key.lua", {.debug_mode = debug_mode});
        int ret = 0;
        // b>0: a={a=1}, a.a=1, a.b=nil→0, return 1
        Call(s, type, "test", ret, 5);
        ASSERT_EQ(ret, 1);
        // b<=0: a={b=2}, a.a=nil→0, a.b=2, return 2
        Call(s, type, "test", ret, -3);
        ASSERT_EQ(ret, 2);
    });
}

TEST(infer, test_table_spec_if_else_same_key_diff_type) {
    // if-else 两分支构造同 key、不同值类型的 table 赋给同一变量。
    // 汇合后特化布局相同（都是 {x}），值类型差异由类型推断处理（int → float 提升）。
    // 详见 test_table_spec_if_else_same_key_diff_type.lua。
    const auto code = InferGetCCode("./infer/test_table_spec_if_else_same_key_diff_type.lua");
    // 分支内构造 table 仍会特化（SET_TABLE_SPEC 出现在分支内部）
    ASSERT_NE(code.find("FlNewTableSpec("), std::string::npos);
    // 汇合后 a.x 仍走 FL_SPEC 偏移读（两分支 layout 相同）
    ASSERT_NE(code.find("->spec)->"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_table_spec_if_else_same_key_diff_type.lua", {.debug_mode = debug_mode});
        double ret = 0.0;
        // cond=1: a={x=10(int)}, return 10.0
        Call(s, type, "test_if_else_same_key_diff_type", ret, 1);
        ASSERT_DOUBLE_EQ(ret, 10.0);
        // cond=0: a={x=2.5(float)}, return 2.5
        Call(s, type, "test_if_else_same_key_diff_type", ret, 0);
        ASSERT_DOUBLE_EQ(ret, 2.5);
    });
}

TEST(infer, test_table_spec_func_param_degrade) {
    const auto code = InferGetCCode("./infer/test_table_spec_func_param_degrade.lua");
    // get_x 里的 tbl.x 属性访问没有特化，因为 tbl 是形参 (T_DYNAMIC)
    ASSERT_NE(code.find("FlGetTableStrId("), std::string::npos);
    ASSERT_EQ(code.find("->spec)->"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_table_spec_func_param_degrade.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_func_param_degrade", ret);
        ASSERT_EQ(ret, 42);
    });
}

TEST(infer, test_spec_int_key) {
    const auto code = InferGetCCode("./infer/test_spec_int_key.lua");
    ASSERT_NE(code.find("FlNewTableSpec("), std::string::npos);
    ASSERT_NE(code.find("->spec)->"), std::string::npos);
    ASSERT_NE(code.find("->spec_vals["), std::string::npos);
    ASSERT_EQ(code.find("FlGetTableInt("), std::string::npos);
    ASSERT_EQ(code.find("FlGetTable("), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_int_key.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_int_key", ret);
        ASSERT_EQ(ret, 150);// 100 + 20 + 30
    });
}

TEST(infer, test_spec_bool_key) {
    const auto code = InferGetCCode("./infer/test_spec_bool_key.lua");
    ASSERT_NE(code.find("FlNewTableSpec("), std::string::npos);
    ASSERT_NE(code.find("->spec)->"), std::string::npos);
    ASSERT_NE(code.find("->spec_vals["), std::string::npos);
    ASSERT_EQ(code.find("FlGetTable("), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_bool_key.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_bool_key", ret);
        ASSERT_EQ(ret, 120);// 100 + 20
    });
}

TEST(infer, test_spec_float_key) {
    const auto code = InferGetCCode("./infer/test_spec_float_key.lua");
    ASSERT_NE(code.find("FlNewTableSpec("), std::string::npos);
    ASSERT_NE(code.find("->spec)->"), std::string::npos);
    ASSERT_NE(code.find("->spec_vals["), std::string::npos);
    ASSERT_EQ(code.find("FlGetTable("), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_float_key.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_float_key", ret);
        ASSERT_EQ(ret, 120);// 100 + 20
    });
}

TEST(infer, test_spec_mixed_keys) {
    const auto code = InferGetCCode("./infer/test_spec_mixed_keys.lua");
    ASSERT_NE(code.find("FlNewTableSpec("), std::string::npos);
    ASSERT_NE(code.find("->spec)->"), std::string::npos);
    ASSERT_NE(code.find("->spec_vals["), std::string::npos);
    ASSERT_EQ(code.find("FlGetTableStrId("), std::string::npos);
    ASSERT_EQ(code.find("FlGetTableInt("), std::string::npos);
    ASSERT_EQ(code.find("FlGetTable("), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_mixed_keys.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_mixed_keys", ret);
        ASSERT_EQ(ret, 1650);// 10+20+30+40+50+100+200+300+400+500
    });
}

TEST(infer, test_spec_non_string_dynamic) {
    const auto code = InferGetCCode("./infer/test_spec_non_string_dynamic.lua");
    // 动态 Key 读取无法特化，因此必须有 FlGetTable 和 FlSetTable
    ASSERT_NE(code.find("FlNewTableSpec("), std::string::npos);
    ASSERT_NE(code.find("FlGetTable("), std::string::npos);
    ASSERT_NE(code.find("FlSetTable("), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_non_string_dynamic.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_dynamic", ret, (int64_t) 1, std::string("x"), true);
        ASSERT_EQ(ret, 150);// 100 + 20 + 30
    });
}

TEST(infer, test_spec_nil_traversal) {
    const auto code = InferGetCCode("./infer/test_spec_nil_traversal.lua");
    ASSERT_NE(code.find("FlGetTableEntry("), std::string::npos);
    ASSERT_NE(code.find(".type_ == VAR_NIL"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_nil_traversal.lua", {.debug_mode = debug_mode});
        std::tuple<int64_t, int64_t> ret;
        Call(s, type, "test_nil_traversal", ret);
        ASSERT_EQ(std::get<0>(ret), 1);
        ASSERT_EQ(std::get<1>(ret), 0);
    });
}

TEST(infer, test_table_spec_negative_int_key) {
    const auto code = InferGetCCode("./infer/test_table_spec_negative_int_key.lua");
    ASSERT_NE(code.find("FlNewTableSpec("), std::string::npos);
    ASSERT_NE(code.find("->spec)->"), std::string::npos);
    ASSERT_NE(code.find("->spec_vals["), std::string::npos);
    ASSERT_NE(code.find("_int__1"), std::string::npos);
    ASSERT_NE(code.find("_int__2"), std::string::npos);
    ASSERT_NE(code.find("_int__3"), std::string::npos);
    ASSERT_EQ(code.find("_int_-1"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_table_spec_negative_int_key.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_neg_int_spec", ret);
        ASSERT_EQ(ret, 1);
    });
}

TEST(infer, test_table_spec_expr_key) {
    const auto code = InferGetCCode("./infer/test_table_spec_func_call_value.lua");
    ASSERT_EQ(code.find("FlNewTableSpec("), std::string::npos);
    ASSERT_EQ(code.find("->spec)->"), std::string::npos);
    ASSERT_NE(code.find("FlNewTable("), std::string::npos);
    ASSERT_NE(code.find("FlTableExpandMulti("), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_table_spec_func_call_value.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_func_call_element", ret);
        ASSERT_EQ(ret, 42);
    });
}

TEST(infer, test_table_spec_var_value) {
    const auto code = InferGetCCode("./infer/test_table_spec_var_value.lua");
    ASSERT_NE(code.find("FlNewTableSpec("), std::string::npos);
    ASSERT_NE(code.find("->spec)->"), std::string::npos);
    ASSERT_NE(code.find("->spec_vals["), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_table_spec_var_value.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_var_value", ret);
        ASSERT_EQ(ret, 30);
        Call(s, type, "test_var_value_write", ret);
        ASSERT_EQ(ret, 99);
    });
}

TEST(infer, test_table_spec_string_negative_int) {
    const auto code = InferGetCCode("./infer/test_table_spec_string_negative_int.lua");
    ASSERT_NE(code.find("FlNewTableSpec("), std::string::npos);
    ASSERT_NE(code.find("->spec)->"), std::string::npos);
    ASSERT_NE(code.find("->spec_vals["), std::string::npos);
    ASSERT_NE(code.find("_int__1"), std::string::npos);
    ASSERT_NE(code.find("_int__2"), std::string::npos);
    ASSERT_EQ(code.find("_int_-1"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_table_spec_string_negative_int.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_string_negative_int", ret);
        ASSERT_EQ(ret, 1);
    });
}

TEST(infer, test_table_spec_reassign_to_table) {
    const auto code = InferGetCCode("./infer/test_table_spec_reassign_to_table.lua");
    ASSERT_NE(code.find("FlNewTableSpec("), std::string::npos);
    ASSERT_NE(code.find("->spec)->"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_table_spec_reassign_to_table.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_reassign_to_spec_table", ret);
        ASSERT_EQ(ret, 30);
        Call(s, type, "test_nil_to_table", ret);
        ASSERT_EQ(ret, 300);
    });
}

// 文件级表绑定 ≡ C++ const：整槽再赋 g={...} 编译期报错（旧「冲突覆盖特化降级」场景不再可达）。
TEST(infer, test_table_spec_global_conflict_ifelse) {
    const auto s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    try {
        CompileFile(s, "./infer/test_table_spec_global_conflict_ifelse.lua", {});
        FakeluaDeleteState(s);
        FAIL() << "reassigning file-level table binding should fail at compile time";
    } catch (const std::exception &e) {
        const std::string msg = e.what();
        EXPECT_NE(msg.find("cannot reassign file-level constant 'g'"), std::string::npos);
        EXPECT_NE(msg.find("test_table_spec_global_conflict_ifelse.lua"), std::string::npos);
        FakeluaDeleteState(s);
    }
}

TEST(infer, test_table_spec_global_crossfunc) {
    const auto s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    try {
        CompileFile(s, "./infer/test_table_spec_global_crossfunc.lua", {});
        FakeluaDeleteState(s);
        FAIL() << "reassigning file-level table binding should fail at compile time";
    } catch (const std::exception &e) {
        const std::string msg = e.what();
        EXPECT_NE(msg.find("cannot reassign file-level constant 'g'"), std::string::npos);
        EXPECT_NE(msg.find("test_table_spec_global_crossfunc.lua"), std::string::npos);
        FakeluaDeleteState(s);
    }
}

// 逆向传播测试：x 初始赋 1 并在后面对其重新赋 string "hello"。
// 逆向传播应当将 x 的初始声明表达式 1 退化为 T_DYNAMIC，
// 从而使 CGen 将 x 声明为 CVar x 而不是 int64_t x，并使用常规的赋值与算术。
TEST(infer, test_infer_reverse_propagation) {
    const auto code = InferGetCCode("./infer/test_infer_reverse_propagation.lua");
    // x 应被声明为 CVar，而不是 int64_t
    ASSERT_NE(code.find("CVar x = "), std::string::npos);
    ASSERT_EQ(code.find("int64_t x"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_reverse_propagation.lua", {.debug_mode = debug_mode});
        std::string ret;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, "hello");
    });
}

// 延迟退化测试：x 初始赋 1，接着执行 x + 1 并赋值给 y，最后对 x 赋 "hello"。
// 虽然 x 后来退化为了 CVar，但在执行 x + 1 时它仍保持为数值。
// 系统应该防止类型污染：y 保持声明为 int64_t，且 x + 1 能够安全解包为 x.data_.i + 1 编译为原生 C 加法。
TEST(infer, test_infer_degrade_later) {
    const auto code = InferGetCCode("./infer/test_infer_degrade_later.lua");
    // x 应被声明为 CVar
    ASSERT_NE(code.find("CVar x = "), std::string::npos);
    // y 应为 int64_t 且不被污染为 CVar
    ASSERT_NE(code.find("int64_t y = "), std::string::npos);
    ASSERT_EQ(code.find("CVar y"), std::string::npos);
    // x 应被解包为 x.data_.i 参与原生 C 加法，不使用动态 OpAdd
    ASSERT_NE(code.find("x.data_.i"), std::string::npos);
    ASSERT_EQ(code.find("FlOpAdd("), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_degrade_later.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 2);
    });
}

// CVar 升级赋值测试：x 初始为 CVar 结构，但中途被赋值为整型 1。
// 虽然在 x + 1 处它的推断类型为 T_INT，但由于它物理上是 CVar，
// 且由于 MergeType(dynamic, int) 依然是 dynamic，
// 故最终生成为动态的 OpAdd，变量 y 同样应当为 CVar。
TEST(infer, test_infer_cvar_to_int) {
    const auto code = InferGetCCode("./infer/test_infer_cvar_to_int.lua");
    // x 应被声明为 CVar
    ASSERT_NE(code.find("CVar x = "), std::string::npos);
    // x + 1 应被编译为动态的 OpAdd，y 也应当是 CVar
    ASSERT_NE(code.find("CVar y = "), std::string::npos);
    // C++ CGen materializes operands into flua_inl_a_* temps; the selfhost compiler inlines the
    // dynamic add instead and falls back to FlOpAdd for non-numeric operands.
    ASSERT_TRUE(code.find("flua_inl_a_") != std::string::npos || code.find("FlOpAdd(") != std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_infer_cvar_to_int.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 2);
    });
}

// 多返回值 / vararg 展开 / 尾位置透传多返回值的函数即使命中数学参数，也不得生成
// 标量特化（特化函数 return FlMakeMulti 会产生非法 C）。
// test(10)=235，test(10.5)=240，其中 factacc(5,1)=120。
TEST(infer, test_jitbug_multi_return_no_spec) {
    const auto code = InferGetCCode("./infer/test_jitbug_multi_return_spec.lua");
    // 通用 CVar 变体必须存在。
    ASSERT_NE(code.find("CVar flua_fn_mr(VarClosure *_CL, CVar x)"), std::string::npos);
    ASSERT_NE(code.find("CVar flua_fn_tailmr(VarClosure *_CL, CVar x)"), std::string::npos);
    // 多返回值函数不得有任何标量特化。
    ASSERT_EQ(code.find("flua_fn_mr_0("), std::string::npos);
    ASSERT_EQ(code.find("flua_fn_mr_1("), std::string::npos);
    // 尾表达式为 vararg 展开，返回元数不确定。
    ASSERT_EQ(code.find("flua_fn_va_0("), std::string::npos);
    ASSERT_EQ(code.find("flua_fn_va_1("), std::string::npos);
    // 尾位置透传多返回值被调函数（mr2 返回 2 个值），同样不得特化。
    ASSERT_EQ(code.find("flua_fn_tailmr_0("), std::string::npos);
    ASSERT_EQ(code.find("flua_fn_tailmr_1("), std::string::npos);
    // 反向锁定：带单值基线的尾递归必须仍能特化（有效返回数经锚点解析为 1）。
    ASSERT_NE(code.find("flua_fn_factacc_0_0("), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_jitbug_multi_return_spec.lua", {.debug_mode = debug_mode});
        int64_t ri = 0;
        Call(s, type, "test", ri, 10);
        ASSERT_EQ(ri, 235);
        double rf = 0;
        Call(s, type, "test", rf, 10.5);
        ASSERT_NEAR(rf, 240.0, 0.001);
    });
}

// 尾参数展开（调用末参为需展开的调用，且含动态类型算术语句宏）不得把语句拼进
// 表达式位置；generic-for 超过 3 个表达式时丢弃位同理。test()=60。
TEST(infer, test_jitbug_tail_expand_stmt) {
    const auto code = InferGetCCode("./infer/test_jitbug_tail_expand_stmt.lua");
    // 语句宏必须先写成独立语句，不能拼进赋值或 (void)() 的表达式位置。
    ASSERT_NE(code.find("flua_call_res_"), std::string::npos);
    ASSERT_NE(code.find("(void)("), std::string::npos);
    ASSERT_EQ(code.find("= do"), std::string::npos);
    ASSERT_EQ(code.find("(void)(do"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_jitbug_tail_expand_stmt.lua", {.debug_mode = debug_mode});
        int64_t ret = -1;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 60);
    });
}

// 只有 return ... 的函数，调用点要展开全部返回值。test(10)=21，test(10.5)=22。
TEST(infer, test_jitbug_vararg_passthrough) {
    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_jitbug_vararg_passthrough.lua", {.debug_mode = debug_mode});
        int64_t ri = 0;
        Call(s, type, "test", ri, 10);
        ASSERT_EQ(ri, 21);
        double rf = 0;
        Call(s, type, "test", rf, 10.5);
        ASSERT_NEAR(rf, 22.0, 0.001);
    });
}

// return a, f() 在 f 返回 0 个值时精确返回数是 1；路径 1 与路径 0 不一致时不可特化。
// test(10)=21（caller_one=11，caller_mixed=10）。
TEST(infer, test_jitbug_return_exact) {
    const auto code = InferGetCCode("./infer/test_jitbug_return_exact.lua");
    ASSERT_NE(code.find("flua_fn_caller_one_0("), std::string::npos);
    ASSERT_EQ(code.find("flua_fn_caller_mixed_0("), std::string::npos);
    ASSERT_EQ(code.find("flua_fn_exactly_one_0("), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_jitbug_return_exact.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test", ret, 10);
        ASSERT_EQ(ret, 21);
    });
}

// 嵌套 local function / 形参遮蔽文件级同名函数时，不得按文件级返回数做标量特化。
// 无同名文件级函数、且嵌套函数精确返回 1 个值时，外层仍特化。test(10)=62。
TEST(infer, test_jitbug_return_scope) {
    const auto code = InferGetCCode("./infer/test_jitbug_return_scope.lua");
    ASSERT_EQ(code.find("flua_fn_shadowed_0("), std::string::npos);
    ASSERT_EQ(code.find("flua_fn_apply_0("), std::string::npos);
    ASSERT_NE(code.find("flua_fn_use_nested_0("), std::string::npos);
    ASSERT_NE(code.find("flua_fn_g_0("), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_jitbug_return_scope.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test", ret, 10);
        ASSERT_EQ(ret, 62);
    });
}

// 顶层函数名为 C 保留入口名（main）或 libc 符号（sin）时，C 符号统一加 flua_fn_
// 前缀；Lua 侧仍按原名调用。
TEST(infer, test_jitbug_reserved_func_name) {
    const auto code = InferGetCCode("./infer/test_jitbug_reserved_func_name.lua");
    ASSERT_NE(code.find("CVar flua_fn_main("), std::string::npos);
    ASSERT_NE(code.find("CVar flua_fn_sin("), std::string::npos);
    ASSERT_EQ(code.find("CVar main("), std::string::npos);
    ASSERT_EQ(code.find("CVar sin("), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_jitbug_reserved_func_name.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "main", ret, 41);
        ASSERT_EQ(ret, 42);
        Call(s, type, "sin", ret, 21);
        ASSERT_EQ(ret, 42);
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 0);
    });
}

// P1-9：while 条件里的 #t / 函数调用 / 表索引 / 整数整除取模必须每轮重新求值。
// 这些操作数经 CompileNumericExp 会输出「while 之外只求值一次的语句 + 临时变量」，
// 必须回退到每轮重新 CompileExp 条件的通用 while(1) 路径；纯简单变量条件则仍保留
// 原生 while 快速路径（检查生成 C 代码）。
TEST(infer, test_jitbug_while_cond_reval) {
    const auto code = InferGetCCode("./infer/test_jitbug_while_cond_reval.lua");
    // 不纯条件走通用路径。
    ASSERT_NE(code.find("while (1) {"), std::string::npos);
    // 纯简单变量条件仍是原生 while 比较（无 IsTrue 临时 bool）。
    ASSERT_NE(code.find("while ((x) < (10)) {"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_jitbug_while_cond_reval.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 0);
    });
}

TEST(infer, test_spec_literal_keys) {
    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_literal_keys.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_hex_key", ret);
        ASSERT_EQ(ret, 48);
        ret = 0;
        Call(s, type, "test_float_one_is_int", ret);
        ASSERT_EQ(ret, 7);
        ret = 0;
        Call(s, type, "test_implicit_after_explicit", ret);
        ASSERT_EQ(ret, 1);
        ret = 0;
        Call(s, type, "test_quote_key", ret);
        ASSERT_EQ(ret, 9);
        ret = 0;
        Call(s, type, "test_spec_assign_pairs", ret);
        ASSERT_EQ(ret, 1);
    });
}

// A math-specialized function must deoptimize to a dynamic variant when a math
// parameter is non-numeric, matching the INTERP backend instead of hard-failing
// at the entry dispatcher (previously TCC/GCC aborted the process here).
TEST(infer, test_spec_deopt) {
    const auto code = InferGetCCode("./infer/test_spec_deopt.lua", true);
    // A dynamic (__dyn) variant is declared and defined for each specialized
    // function, with the same CVar signature as the entry dispatcher.
    ASSERT_NE(code.find("CVar flua_fn_deopt_guard__dyn(VarClosure *_CL, CVar x);"), std::string::npos);
    ASSERT_NE(code.find("CVar flua_fn_deopt_multi__dyn(VarClosure *_CL, CVar a, CVar b);"), std::string::npos);
    // Dispatcher routes non-numeric math arguments to the dynamic variant.
    ASSERT_NE(code.find(".type_ != VAR_INT"), std::string::npos);
    ASSERT_NE(code.find("flua_fn_deopt_guard__dyn(_CL"), std::string::npos);
    // The dynamic body itself is emitted (not only forward-declared).
    ASSERT_NE(code.find("CVar flua_fn_deopt_guard__dyn(VarClosure *_CL, CVar x) {"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_deopt.lua", {.debug_mode = debug_mode});

        int64_t ret = 0;
        Call(s, type, "test_deopt", ret);
        ASSERT_EQ(ret, 0);

        // Numeric path still goes through specialized variants.
        Call(s, type, "deopt_guard", ret, 10);
        ASSERT_EQ(ret, 11);
        Call(s, type, "deopt_multi", ret, 1, 2);
        ASSERT_EQ(ret, 4);

        // Non-numeric path deoptimizes into the function body (type() guards).
        Call(s, type, "deopt_guard", ret, "abc");
        ASSERT_EQ(ret, -1);
        Call(s, type, "deopt_guard", ret, true);
        ASSERT_EQ(ret, -1);
        Call(s, type, "deopt_multi", ret, "x", 2);
        ASSERT_EQ(ret, 0);
        Call(s, type, "deopt_multi", ret, 2, "y");
        ASSERT_EQ(ret, 0);

        // Dynamic variant may return a different kind of value (string).
        ret = 0;
        Call(s, type, "deopt_kind", ret, 5);
        ASSERT_EQ(ret, 105);
        std::string sret;
        Call(s, type, "deopt_kind", sret, "z");
        ASSERT_EQ(sret, "kind");

        // Real arithmetic errors stay pcall-catchable Lua errors instead of
        // aborting the process (test_deopt already asserts pcall() == false
        // in Lua; here verify the C++ boundary catches the same failure).
        try {
            int64_t bad = 0;
            Call(s, type, "deopt_arith", bad, "abc");
            FAIL() << "expected arithmetic error for non-numeric argument";
        } catch (const std::exception &) {
            // expected
        }
        Call(s, type, "deopt_arith", ret, 41);
        ASSERT_EQ(ret, 42);

        // Fallback for unsupported operations inside trial numeric expressions
        Call(s, type, "deopt_unsupported_ops", ret, 5);
        ASSERT_EQ(ret, 10);
        Call(s, type, "deopt_unsupported_ops", ret, "z");
        ASSERT_EQ(ret, -1);

        // Specialized function with no explicit return at block end
        CVar nil_ret;
        Call(s, type, "deopt_noreturn", nil_ret, 10);
        ASSERT_EQ(nil_ret.type_, static_cast<int>(VarType::Nil));
        Call(s, type, "deopt_noreturn", nil_ret, "abc");
        ASSERT_EQ(nil_ret.type_, static_cast<int>(VarType::Nil));
    });
}

TEST(infer, test_spec_miss_exception) {
    try {
        throw FakeluaSpecMissException("test spec miss signal");
    } catch (const FakeluaSpecMissException &e) {
        ASSERT_TRUE(std::string(e.what()).find("test spec miss signal") != std::string::npos);
    }
}

// Multi-assign: all RHS and all LHS table base/key exprs evaluate before stores.
TEST(infer, test_multi_assign_lhs_eval) {
    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_multi_assign_lhs_eval.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test_index_before_store", ret);
        ASSERT_EQ(ret, 1);
        Call(s, type, "test_dot_base_before_store", ret);
        ASSERT_EQ(ret, 1);
        Call(s, type, "test_side_effect_key", ret);
        ASSERT_EQ(ret, 1);
        Call(s, type, "test_lhs_before_rhs_order", ret);
        ASSERT_EQ(ret, 1);
        Call(s, type, "test_simple_swap", ret);
        ASSERT_EQ(ret, 1);
    });
}

// Nested non-vararg captures outer ...; nested vararg uses its own.
TEST(infer, test_nested_capture_outer_vararg) {
    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_nested_capture_outer_vararg.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test_capture_outer_vararg", ret);
        ASSERT_EQ(ret, 1);
        Call(s, type, "test_nested_own_vararg", ret);
        ASSERT_EQ(ret, 1);
        Call(s, type, "test_funcdef_capture_outer_vararg", ret);
        ASSERT_EQ(ret, 1);
    });
}

// ---------------------------------------------------------------------------
// 文件级函数绑定（local function / 函数字面量初始化的 local / function 声明）
// 是「名字即函数」绑定：读取处直接构造闭包，没有可写槽位。再赋值必须编译期报错，
// 而不是解释器静默丢弃写入、CGen 生成对右值赋值的非法 C。
// ---------------------------------------------------------------------------

static void ExpectCompileErrorContains(const std::string &lua_file, const std::string &expect) {
    const auto s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    bool thrown = false;
    try {
        CompileFile(s, lua_file.c_str(), {});
    } catch (const std::exception &e) {
        thrown = true;
        const std::string msg = e.what();
        EXPECT_NE(msg.find(expect), std::string::npos) << "compile error for " << lua_file << ": " << msg;
        EXPECT_NE(msg.find(lua_file), std::string::npos) << "error must carry the Lua file location: " << msg;
    }
    FakeluaDeleteState(s);
    ASSERT_TRUE(thrown) << "reassigning " << lua_file << " should fail at compile time";
}

TEST(infer, test_global_func_reassign_localfunction) {
    ExpectCompileErrorContains("./infer/test_global_func_reassign_localfunction.lua", "cannot reassign file-level function 'handler'");
}

TEST(infer, test_global_func_reassign_funclit) {
    ExpectCompileErrorContains("./infer/test_global_func_reassign_funclit.lua", "cannot reassign file-level function 'handler'");
}

TEST(infer, test_global_func_reassign_globalfunc) {
    ExpectCompileErrorContains("./infer/test_global_func_reassign_globalfunc.lua", "cannot reassign file-level function 'handler'");
}

// 多名声明的常量初始化与单名一致（使用方 bug 报告问题 2a）。
TEST(infer, test_global_const_reassign_multi_names) {
    ExpectCompileErrorContains("./infer/test_global_const_reassign_multi_names.lua", "cannot reassign file-level constant 'a'");
}

// 函数内同名局部变量是独立槽位：赋值合法，不得误报。
TEST(infer, test_global_func_shadow_local_ok) {
    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_global_func_shadow_local_ok.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "init", ret);
        ASSERT_EQ(ret, 6);
    });
}

// 复杂初值经 __fakelua_init 后仍是文件级常量：异型整槽再赋（number→table）编译期报错。
TEST(infer, test_global_rebind_heterogeneous) {
    ExpectCompileErrorContains("./infer/test_global_rebind_heterogeneous.lua", "cannot reassign file-level constant 'stat'");
}

// 复杂初值 local x = f() 再赋同样报错。
TEST(infer, test_global_const_complex_reassign) {
    ExpectCompileErrorContains("./infer/test_global_const_complex_reassign.lua", "cannot reassign file-level constant 'x'");
}

// 字段赋值 t.a = 1：编译期允许（FAKELUA_SET_TABLE）；运行期 CONST_FLAG 抛错。
TEST(infer, test_global_const_field_assign_ok) {
    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_global_const_field_assign_ok.lua", {.debug_mode = debug_mode});
        int ret = 0;
        EXPECT_THROW(Call(s, type, "touch", ret), std::exception);
    });
}

TEST(infer, goto_label_visibility_and_local_function_const_validation) {
    FakeluaStateGuard guard;
    State *s = guard.GetState();

    // Missing goto label rejected by semantic analysis / codegen
    EXPECT_THROW(CompileString(s, ReadLuaSource("./infer/test_goto_missing_label_error.lua"),
                               {}),
                 std::exception);

    // Const reassignment inside local function rejected
    EXPECT_THROW(CompileString(s, ReadLuaSource("./infer/test_const_reassign_in_local_function_error.lua"),
                               {}),
                 std::exception);

    // Valid forward and backward goto in interpreter + JIT
    CompileString(s, ReadLuaSource("./infer/test_goto_forward_backward_valid.lua"),
                  {});
    for (auto jt : AllJitTypes()) {
        int64_t r = 0;
        Call(s, jt, "GotoValid.run_goto", r);
        EXPECT_EQ(r, 10);
    }
}

TEST(infer, c_identifier_collisions_between_reserved_word_aliases_and_user_names) {
    FakeluaStateGuard state;
    State *s = state.GetState();
    CompileString(s, ReadLuaSource("./infer/test_c_identifier_reserved_word_collisions.lua"),
                  {});
    for (auto jit_type: AllJitTypes()) {
        int64_t r = 0;
        Call(s, jit_type, "reserved_locals", r);
        EXPECT_EQ(r, 6);
        Call(s, jit_type, "reserved_file_level", r);
        EXPECT_EQ(r, 9);
    }
}

TEST(infer, last_generated_c_code_contains_translated_function_after_compile) {
    FakeluaStateGuard state;
    State *s = state.GetState();
    CompileConfig config;
    config.aot_mode = true;
    CompileString(s, ReadLuaSource("./infer/test_last_generated_c_code_add_two.lua"), config);
    const std::string code = GetLastGeneratedCCode(s);
    EXPECT_FALSE(code.empty());
    EXPECT_NE(code.find("add_two"), std::string::npos);
    CompileConfig record;
    record.record_c_code = true;
    CompileString(s, ReadLuaSource("./infer/test_last_recorded_c_code_sub_two.lua"), record);
    EXPECT_NE(GetLastRecordedCCode(s).find("sub_two"), std::string::npos);
}

// Specialized math parameter reassigned to wider types (int->float, int/float->dynamic):
// entry C signature stays specialized (int64_t/double) using collision-free __fl_param_<cname>,
// while the body declares a widened local slot so arithmetic is never silently truncated.
TEST(infer, test_spec_param_reassign_widen) {
    const auto code = InferGetCCode("./infer/test_spec_param_reassign.lua");

    // 1. Int-specialized variant widens via __fl_param_ and double local; all-float variant stays direct.
    ASSERT_NE(code.find("apply_multipliers_0_0_0_0(int64_t __fl_param_asa, int64_t __fl_param_aha, int64_t __fl_param_abrk, int64_t __fl_param_dsa)"), std::string::npos);
    ASSERT_NE(code.find("double asa = (double)__fl_param_asa;"), std::string::npos);
    ASSERT_NE(code.find("apply_multipliers_1_1_1_1(double asa, double aha, double abrk, double dsa)"), std::string::npos);

    // 2. Dynamic widening on a specialized math param declares a CVar local boxed from __fl_param_x.
    ASSERT_NE(code.find("widen_to_dynamic_0(int64_t __fl_param_x, CVar dyn_val, CVar flag)"), std::string::npos);
    ASSERT_NE(code.find("CVar x = (CVar){.type_ = VAR_INT, .data_.i = (int64_t)(__fl_param_x)};"), std::string::npos);
    ASSERT_NE(code.find("widen_to_dynamic_1(double __fl_param_x, CVar dyn_val, CVar flag)"), std::string::npos);
    ASSERT_NE(code.find("CVar x = (CVar){.type_ = VAR_FLOAT, .data_.f = (double)(__fl_param_x)};"), std::string::npos);

    // 3. Unmodified param (even with inner-block shadow) keeps direct int64_t x without __fl_param_.
    ASSERT_NE(code.find("unchanged_param_0(int64_t x)"), std::string::npos);

    InferRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./infer/test_spec_param_reassign.lua", {.debug_mode = debug_mode});

        // Chained multiply-add: int inputs must NOT be truncated.
        // asa=12.5, aha=22.5, abrk=22.5, dsa=60+12.5=72.5 -> sum = 130.0
        double dret = 0.0;
        Call(s, type, "apply_multipliers", dret, 10, 20, 30, 40);
        ASSERT_DOUBLE_EQ(dret, 130.0);
        // Odd ints that produce fractional intermediates: asa=3.75, aha=6.0, abrk=5.25, dsa=13.5+3.75=17.25 -> 32.25
        Call(s, type, "apply_multipliers", dret, 3, 5, 7, 9);
        ASSERT_DOUBLE_EQ(dret, 32.25);
        Call(s, type, "apply_multipliers", dret, 3.0, 5.0, 7.0, 9.0);
        ASSERT_DOUBLE_EQ(dret, 32.25);

        // Conditional branch widening.
        Call(s, type, "branch_widen", dret, 3, true);
        ASSERT_DOUBLE_EQ(dret, 4.5);
        Call(s, type, "branch_widen", dret, 3, false);
        ASSERT_DOUBLE_EQ(dret, 3.0);

        // Loop widening & loop-carried use before widen.
        Call(s, type, "loop_widen", dret, 1);
        ASSERT_DOUBLE_EQ(dret, 3.375);
        Call(s, type, "loop_use_before_widen", dret, 10);
        ASSERT_DOUBLE_EQ(dret, 47.5);

        // Widening to string, nil, table (both int and float inputs).
        std::string sret;
        Call(s, type, "widen_to_string", sret, 10, true);
        ASSERT_EQ(sret, "done");
        Call(s, type, "widen_to_string", sret, 10.5, true);
        ASSERT_EQ(sret, "done");
        int iret = 0;
        Call(s, type, "widen_to_string", iret, 10, false);
        ASSERT_EQ(iret, 11);
        Call(s, type, "widen_to_string", dret, 10.5, false);
        ASSERT_DOUBLE_EQ(dret, 11.5);

        CVar vret;
        Call(s, type, "widen_to_nil", vret, 5, true);
        ASSERT_EQ(static_cast<VarType>(vret.type_), VarType::Nil);
        Call(s, type, "widen_to_nil", vret, 5.5, true);
        ASSERT_EQ(static_cast<VarType>(vret.type_), VarType::Nil);
        Call(s, type, "widen_to_nil", iret, 5, false);
        ASSERT_EQ(iret, 10);

        Call(s, type, "widen_to_table", iret, 41);
        ASSERT_EQ(iret, 42);
        Call(s, type, "widen_to_table", dret, 41.5);
        ASSERT_DOUBLE_EQ(dret, 42.5);

        // Collision safety with *_in and __fl_param_* names.
        Call(s, type, "collide_with_in_suffix", dret, 3, 5);
        ASSERT_DOUBLE_EQ(dret, 11.25);
        Call(s, type, "collide_with_fl_prefix", dret, 3, 5);
        ASSERT_DOUBLE_EQ(dret, 8.75);

        // Unmodified param with inner shadow.
        Call(s, type, "unchanged_param", iret, 10);
        ASSERT_EQ(iret, 22);

        // Specialized math param widened to T_DYNAMIC via runtime string/nil/float.
        Call(s, type, "widen_to_dynamic", sret, 10, "runtime_str", true);
        ASSERT_EQ(sret, "runtime_str");
        Call(s, type, "widen_to_dynamic", sret, 10.5, "runtime_str", true);
        ASSERT_EQ(sret, "runtime_str");
        Call(s, type, "widen_to_dynamic", iret, 10, "runtime_str", false);
        ASSERT_EQ(iret, 11);
        Call(s, type, "widen_to_dynamic", dret, 10.5, "runtime_str", false);
        ASSERT_DOUBLE_EQ(dret, 11.5);

        // Recursive specialized widening.
        Call(s, type, "rec_scale", dret, 8, 3);
        ASSERT_DOUBLE_EQ(dret, 27.0);
        Call(s, type, "rec_scale", dret, 1, 3);
        ASSERT_DOUBLE_EQ(dret, 3.375);
    });
}
