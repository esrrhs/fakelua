#include "compile/compiler.h"
#include "compile/c_runtime_header.h"
#include "fakelua.h"
#include "jit/gcc_cache.h"
#include "state/const_string.h"
#include "state/state.h"
#include "test_jit.h"
#include "util/file_util.h"
#include "var/var_multi.h"
#include "var/var_string.h"
#include "var/var_type.h"
#include "gtest/gtest.h"
#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <fstream>
#include <string>
#include <tuple>
#include <thread>
#if defined(_WIN32)
#define NOMINMAX
#include <windows.h>
#else
#include <sys/wait.h>
#include <unistd.h>
#endif

using namespace fakelua;

// Helper: convert CVar table to an owned VarInterface for test verification.
// FakeluaToNativeObj hands back a heap object; the caller has to delete it.
static std::unique_ptr<VarInterface> TableToVi(State *s, const CVar &cv) {
    return std::unique_ptr<VarInterface>(inter::FakeluaToNativeObj(s, cv));
}

// Helper: find value VarInterface* by int key in a VarInterface table.
static VarInterface *ViFindVal(VarInterface *t, int64_t key) {
    for (size_t i = 0; i < t->ViGetTableSize(); ++i) {
        auto kv = t->ViGetTableKv(i);
        if (kv.first->ViGetType() == VarInterface::Type::INT && kv.first->ViGetInt() == key) return kv.second;
    }
    return nullptr;
}

// Helper: find value VarInterface* by string key in a VarInterface table.
static VarInterface *ViFindVal(VarInterface *t, const std::string &key) {
    for (size_t i = 0; i < t->ViGetTableSize(); ++i) {
        auto kv = t->ViGetTableKv(i);
        if (kv.first->ViGetType() == VarInterface::Type::STRING && kv.first->ViGetString() == key) return kv.second;
    }
    return nullptr;
}

// Helper: find int value by int key in a VarInterface table.
static int64_t ViTableGetInt(VarInterface *t, int64_t key) {
    auto *v = ViFindVal(t, key);
    return v && v->ViGetType() == VarInterface::Type::INT ? v->ViGetInt() : INT64_MIN;
}

// Helper: find int value by string key in a VarInterface table.
static int64_t ViTableGetInt(VarInterface *t, const std::string &key) {
    auto *v = ViFindVal(t, key);
    return v && v->ViGetType() == VarInterface::Type::INT ? v->ViGetInt() : INT64_MIN;
}

// Helper: find string value by string key in a VarInterface table.
static std::string ViTableGetStr(VarInterface *t, const std::string &key) {
    auto *v = ViFindVal(t, key);
    return v && v->ViGetType() == VarInterface::Type::STRING ? std::string(v->ViGetString()) : "";
}

// Helper: find string value by int key in a VarInterface table.
static std::string ViTableGetStr(VarInterface *t, int64_t key) {
    auto *v = ViFindVal(t, key);
    return v && v->ViGetType() == VarInterface::Type::STRING ? std::string(v->ViGetString()) : "";
}

template <typename Key>
static int64_t ViTableGetInt(const std::unique_ptr<VarInterface> &t, const Key &key) {
    return ViTableGetInt(t.get(), key);
}

template <typename Key>
static std::string ViTableGetStr(const std::unique_ptr<VarInterface> &t, const Key &key) {
    return ViTableGetStr(t.get(), key);
}

static void JitterRunHelper(const std::function<void(State *, JITType, bool)> &f) {
    const auto s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    SetVarInterfaceNewFunc(s, []() { return new SimpleVarImpl(); });
    for (const auto type: AllJitTypes()) {
        f(s, type, true);
        f(s, type, false);
    }
    FakeluaDeleteState(s);
}

TEST(jitter, empty_file) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) { CompileFile(s, "./jit/test_empty_file.lua", {.debug_mode = debug_mode}); });
}

TEST(jitter, empty_func) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_empty_func.lua", {.debug_mode = debug_mode});
        CVar ret;
        Call(s, type, "test", ret);
        ASSERT_EQ(AsVar(ret).Type(), VarType::Nil);
    });
}

TEST(jitter, empty_local_func) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_empty_local_func.lua", {.debug_mode = debug_mode});
        CVar ret;
        Call(s, type, "test", ret);
        ASSERT_EQ(AsVar(ret).Type(), VarType::Nil);
    });
}

TEST(jitter, multi_return) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_multi_return.lua", {.debug_mode = debug_mode});
        CVar ret;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret.type_, static_cast<int>(VarType::Multi));
        VarMulti *m = ret.data_.m;
        ASSERT_EQ(m->GetCount(), 5);
        ASSERT_EQ(m->GetVars()[0].type_, static_cast<int>(VarType::Int));
        ASSERT_EQ(m->GetVars()[0].data_.i, 1);
        ASSERT_EQ(m->GetVars()[1].type_, static_cast<int>(VarType::Float));
        ASSERT_DOUBLE_EQ(m->GetVars()[1].data_.f, 2.3);
        ASSERT_EQ(m->GetVars()[2].type_, static_cast<int>(VarType::Bool));
        ASSERT_FALSE(m->GetVars()[2].data_.b);
        ASSERT_EQ(m->GetVars()[3].type_, static_cast<int>(VarType::Bool));
        ASSERT_TRUE(m->GetVars()[3].data_.b);
        ASSERT_EQ(m->GetVars()[4].type_, static_cast<int>(VarType::StringId));
    });
}

TEST(jitter, multi_return_call) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_multi_return_call.lua", {.debug_mode = debug_mode});
        CVar ret;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret.type_, static_cast<int>(VarType::Multi));
        VarMulti *m = ret.data_.m;
        ASSERT_EQ(m->GetCount(), 3);
        ASSERT_EQ(m->GetVars()[0].type_, static_cast<int>(VarType::StringId));
        ASSERT_EQ(m->GetVars()[1].type_, static_cast<int>(VarType::Int));
        ASSERT_EQ(m->GetVars()[1].data_.i, 1);
        ASSERT_EQ(m->GetVars()[2].type_, static_cast<int>(VarType::Float));
        ASSERT_DOUBLE_EQ(m->GetVars()[2].data_.f, 2.3);
    });
}

TEST(jitter, multi_return_call_ex) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_multi_return_call_ex.lua", {.debug_mode = debug_mode});
        CVar ret;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret.type_, static_cast<int>(VarType::Multi));
        VarMulti *m = ret.data_.m;
        ASSERT_EQ(m->GetCount(), 3);
        ASSERT_EQ(m->GetVars()[0].type_, static_cast<int>(VarType::StringId));
        ASSERT_EQ(m->GetVars()[1].type_, static_cast<int>(VarType::Int));
        ASSERT_EQ(m->GetVars()[1].data_.i, 1);
        ASSERT_EQ(m->GetVars()[2].type_, static_cast<int>(VarType::Float));
        ASSERT_DOUBLE_EQ(m->GetVars()[2].data_.f, 2.4);
    });
}

TEST(jitter, multi_return_sub) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_multi_return_sub.lua", {.debug_mode = debug_mode});
        CVar ret;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret.type_, static_cast<int>(VarType::Multi));
        VarMulti *m = ret.data_.m;
        ASSERT_EQ(m->GetCount(), 3);
        ASSERT_EQ(m->GetVars()[0].type_, static_cast<int>(VarType::StringId));
        ASSERT_EQ(m->GetVars()[1].type_, static_cast<int>(VarType::Int));
        ASSERT_EQ(m->GetVars()[1].data_.i, 1);
        ASSERT_EQ(m->GetVars()[2].type_, static_cast<int>(VarType::Float));
        ASSERT_DOUBLE_EQ(m->GetVars()[2].data_.f, 2.3);
    });
}

TEST(jitter, multi_return_multi) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_multi_return_multi.lua", {.debug_mode = debug_mode});
        CVar ret;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret.type_, static_cast<int>(VarType::Multi));
        VarMulti *m = ret.data_.m;
        ASSERT_EQ(m->GetCount(), 5);
        ASSERT_EQ(m->GetVars()[0].type_, static_cast<int>(VarType::Int));
        ASSERT_EQ(m->GetVars()[0].data_.i, 1);
        ASSERT_EQ(m->GetVars()[1].type_, static_cast<int>(VarType::Int));
        ASSERT_EQ(m->GetVars()[1].data_.i, 2);
        ASSERT_EQ(m->GetVars()[2].type_, static_cast<int>(VarType::Int));
        ASSERT_EQ(m->GetVars()[2].data_.i, 3);
        ASSERT_EQ(m->GetVars()[3].type_, static_cast<int>(VarType::Int));
        ASSERT_EQ(m->GetVars()[3].data_.i, 4);
        ASSERT_EQ(m->GetVars()[4].type_, static_cast<int>(VarType::Int));
        ASSERT_EQ(m->GetVars()[4].data_.i, 5);
    });
}

TEST(jitter, multi_return_multi_ex) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_multi_return_multi_ex.lua", {.debug_mode = debug_mode});
        CVar ret;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret.type_, static_cast<int>(VarType::Multi));
        VarMulti *m = ret.data_.m;
        ASSERT_EQ(m->GetCount(), 4);
        ASSERT_EQ(m->GetVars()[0].type_, static_cast<int>(VarType::Int));
        ASSERT_EQ(m->GetVars()[0].data_.i, 1);
        ASSERT_EQ(m->GetVars()[1].type_, static_cast<int>(VarType::Int));
        ASSERT_EQ(m->GetVars()[1].data_.i, 2);
        ASSERT_EQ(m->GetVars()[2].type_, static_cast<int>(VarType::Int));
        ASSERT_EQ(m->GetVars()[2].data_.i, 3);
        ASSERT_EQ(m->GetVars()[3].type_, static_cast<int>(VarType::Int));
        ASSERT_EQ(m->GetVars()[3].data_.i, 6);
    });
}

TEST(jitter, multi_return_table_expand) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_multi_return_table_expand.lua", {.debug_mode = debug_mode});
        CVar ret;
        Call(s, type, "test", ret);
        auto t = TableToVi(s, ret);
        ASSERT_EQ(t->ViGetTableSize(), 4);
        ASSERT_EQ(ViTableGetInt(t, 1), 1);
        ASSERT_EQ(ViTableGetInt(t, 2), 2);
        ASSERT_EQ(ViTableGetInt(t, 3), 3);
        ASSERT_EQ(ViTableGetInt(t, 4), 4);
    });
}

TEST(jitter, multi_return_table_truncate) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_multi_return_table_truncate.lua", {.debug_mode = debug_mode});
        CVar ret;
        Call(s, type, "test", ret);
        auto t = TableToVi(s, ret);
        ASSERT_EQ(t->ViGetTableSize(), 4);
        ASSERT_EQ(ViTableGetInt(t, 1), 1);
        ASSERT_EQ(ViTableGetInt(t, 2), 2);
        ASSERT_EQ(ViTableGetInt(t, 3), 3);
        ASSERT_EQ(ViTableGetInt(t, 4), 5);
    });
}

TEST(jitter, multi_return_table_keyed_val) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_multi_return_table_keyed_val.lua", {.debug_mode = debug_mode});
        CVar ret;
        Call(s, type, "test", ret);
        auto t = TableToVi(s, ret);
        ASSERT_EQ(ViTableGetInt(t, "a"), 3);
        // key "b" not present → sentinel
        ASSERT_EQ(ViTableGetInt(t, "b"), INT64_MIN);
    });
}

TEST(jitter, multi_return_table_keyed_exp) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_multi_return_table_keyed_exp.lua", {.debug_mode = debug_mode});
        CVar ret;
        Call(s, type, "test", ret);
        auto t = TableToVi(s, ret);
        // Keys are integers: 3 -> "hello", 4 -> nil (not present)
        ASSERT_EQ(ViTableGetStr(t, 3), "hello");
        ASSERT_EQ(ViTableGetStr(t, 4), "");
    });
}

TEST(jitter, multi_return_table_indexing) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_multi_return_table_indexing.lua", {.debug_mode = debug_mode});
        CVar ret;
        Call(s, type, "test_get", ret);
        ASSERT_EQ(ret.type_, static_cast<int>(VarType::StringId));
        ASSERT_EQ(ConstString::GetString(ret.data_.i), "val3");

        Call(s, type, "test_set", ret);
        auto t = TableToVi(s, ret);
        // Keys are integers: 3 -> "inserted", 4 -> nil (not present)
        ASSERT_EQ(ViTableGetStr(t, 3), "inserted");
        ASSERT_EQ(ViTableGetStr(t, 4), "");
    });
}

TEST(jitter, multi_return_expr_arith) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_multi_return_expr_arith.lua", {.debug_mode = debug_mode});
        CVar ret;

        // 加法
        Call(s, type, "test_plus", ret);
        ASSERT_EQ(ret.type_, static_cast<int>(VarType::Int));
        ASSERT_EQ(ret.data_.i, 15);// 5 + 10

        // 减法
        Call(s, type, "test_minus", ret);
        ASSERT_EQ(ret.type_, static_cast<int>(VarType::Int));
        ASSERT_EQ(ret.data_.i, -90);// 10 - 100

        // 等于比较
        Call(s, type, "test_compare_eq", ret);
        ASSERT_EQ(ret.type_, static_cast<int>(VarType::Bool));
        ASSERT_TRUE(ret.data_.b);// 10 == 10

        // 逻辑非
        Call(s, type, "test_logical_not", ret);
        ASSERT_EQ(ret.type_, static_cast<int>(VarType::Bool));
        ASSERT_FALSE(ret.data_.b);// not 10

        // 长度运算符
        Call(s, type, "test_unop_len", ret);
        ASSERT_EQ(ret.type_, static_cast<int>(VarType::Int));
        ASSERT_EQ(ret.data_.i, 5);// #"hello"

        // string concatenation
        Call(s, type, "test_concat", ret);
        ASSERT_EQ(ret.type_, static_cast<int>(VarType::String));
        ASSERT_EQ(AsVar(ret).GetString()->Str(), "hello_suffix");

        // logical and
        Call(s, type, "test_logical_and", ret);
        ASSERT_EQ(ret.type_, static_cast<int>(VarType::StringId));
        ASSERT_EQ(ConstString::GetString(ret.data_.i), "yes");

        // logical or
        Call(s, type, "test_logical_or", ret);
        ASSERT_EQ(ret.type_, static_cast<int>(VarType::Bool));
        ASSERT_TRUE(ret.data_.b);
    });
}

TEST(jitter, multi_return_expr_control) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_multi_return_expr_control.lua", {.debug_mode = debug_mode});
        CVar ret;

        // if条件
        Call(s, type, "test_if", ret);
        ASSERT_EQ(ret.type_, static_cast<int>(VarType::Int));
        ASSERT_EQ(ret.data_.i, 1);

        // while条件
        Call(s, type, "test_while", ret);
        ASSERT_EQ(ret.type_, static_cast<int>(VarType::Int));
        ASSERT_EQ(ret.data_.i, 3);

        // for参数
        Call(s, type, "test_for", ret);
        ASSERT_EQ(ret.type_, static_cast<int>(VarType::Int));
        ASSERT_EQ(ret.data_.i, 15);// 1 + 2 + 3 + 4 + 5
    });
}

TEST(jitter, multi_return_expr_assign) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_multi_return_expr_assign.lua", {.debug_mode = debug_mode});
        CVar ret;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret.type_, static_cast<int>(VarType::Multi));
        VarMulti *m = ret.data_.m;
        ASSERT_EQ(m->GetCount(), 2);
        ASSERT_EQ(m->GetVars()[0].type_, static_cast<int>(VarType::Int));
        ASSERT_EQ(m->GetVars()[0].data_.i, 10);
        ASSERT_EQ(m->GetVars()[1].type_, static_cast<int>(VarType::Int));
        ASSERT_EQ(m->GetVars()[1].data_.i, 100);
    });
}

#if FAKELUA_WITH_TIMER
// Extra expressions in local declarations are evaluated (side effects)
TEST(jitter, local_extra_expr_side_effect) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_local_extra_expr_side_effect.lua", {.debug_mode = debug_mode});
        CVar ret;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret.type_, static_cast<int>(VarType::Multi));
        VarMulti *m = ret.data_.m;
        ASSERT_EQ(m->GetCount(), 2);
        ASSERT_EQ(m->GetVars()[0].type_, static_cast<int>(VarType::Int));
        ASSERT_EQ(m->GetVars()[0].data_.i, 1);
        ASSERT_EQ(m->GetVars()[1].type_, static_cast<int>(VarType::Int));
        ASSERT_EQ(m->GetVars()[1].data_.i, 1);
    });
}

// Multiple extra function calls are all evaluated
TEST(jitter, local_func_call_side_effect) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_local_extra_expr_side_effect.lua", {.debug_mode = debug_mode});
        CVar ret;
        Call(s, type, "test_func_call", ret);
        ASSERT_EQ(ret.type_, static_cast<int>(VarType::Multi));
        VarMulti *m = ret.data_.m;
        ASSERT_EQ(m->GetCount(), 2);
        ASSERT_EQ(m->GetVars()[0].type_, static_cast<int>(VarType::Int));
        ASSERT_EQ(m->GetVars()[0].data_.i, 1);
        ASSERT_EQ(m->GetVars()[1].type_, static_cast<int>(VarType::Int));
        ASSERT_EQ(m->GetVars()[1].data_.i, 2);
    });
}

#endif
// Extra expression values are discarded correctly
TEST(jitter, local_values_discarded) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_local_extra_expr_side_effect.lua", {.debug_mode = debug_mode});
        CVar ret;
        Call(s, type, "test_values_discarded", ret);
        ASSERT_EQ(ret.type_, static_cast<int>(VarType::Multi));
        VarMulti *m = ret.data_.m;
        ASSERT_EQ(m->GetCount(), 2);
        ASSERT_EQ(m->GetVars()[0].type_, static_cast<int>(VarType::Int));
        ASSERT_EQ(m->GetVars()[0].data_.i, 10);
        ASSERT_EQ(m->GetVars()[1].type_, static_cast<int>(VarType::Int));
        ASSERT_EQ(m->GetVars()[1].data_.i, 99);
    });
}

// Global const variable definitions
TEST(jitter, const_define) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_const_define.lua", {.debug_mode = debug_mode});
        int i = 0;
        Call(s, type, "test", i);
        ASSERT_EQ(i, 1);
    });
}

TEST(jitter, multi_const_define) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_multi_const_define.lua", {.debug_mode = debug_mode});

        CVar ret0 = {};
        int ret1 = 0;
        bool ret2 = false;
        bool ret3 = false;
        std::string ret4;
        double ret5;
        Call(s, type, "test0", ret0);
        Call(s, type, "test1", ret1);
        Call(s, type, "test2", ret2);
        Call(s, type, "test3", ret3);
        Call(s, type, "test4", ret4);
        Call(s, type, "test5", ret5);

        ASSERT_EQ(AsVar(ret0).Type(), VarType::Nil);
        ASSERT_EQ(ret1, 1);
        ASSERT_EQ(ret2, false);
        ASSERT_EQ(ret3, true);
        ASSERT_EQ(ret4, "test");
        ASSERT_NEAR(ret5, 2.3, 0.001);
    });
}

TEST(jitter, empty_func_with_params) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_empty_func_with_params.lua", {.debug_mode = debug_mode});

        int ret1 = 0;
        bool ret2 = false;
        std::string ret3;
        double ret4 = 0;
        Call(s, type, "test1", ret1, 2.3, "test", true, 1);
        Call(s, type, "test2", ret2, 2.3, "test", true, 1);
        Call(s, type, "test3", ret3, 2.3, "test", true, 1);
        Call(s, type, "test4", ret4, 2.3, "test", true, 1);
        ASSERT_EQ(ret1, 1);
        ASSERT_EQ(ret2, true);
        ASSERT_EQ(ret3, "test");
        ASSERT_NEAR(ret4, 2.3, 0.001);
    });
}

TEST(jitter, variadic_func) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_variadic_func.lua", {.debug_mode = debug_mode});
        CVar ret;
        Call(s, type, "run_test", ret);
        ASSERT_EQ(ret.type_, static_cast<int>(VarType::Multi));
        auto m = ret.data_.m;
        ASSERT_EQ(m->GetCount(), 2);
        ASSERT_EQ(m->GetVars()[0].type_, static_cast<int>(VarType::Int));
        ASSERT_EQ(m->GetVars()[0].data_.i, 10);
        ASSERT_EQ(m->GetVars()[1].type_, static_cast<int>(VarType::Int));
        ASSERT_EQ(m->GetVars()[1].data_.i, 20);
    });
}

TEST(jitter, variadic_func_with_params) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_variadic_func_with_params.lua", {.debug_mode = debug_mode});
        CVar ret;
        Call(s, type, "run_test", ret);
        ASSERT_EQ(ret.type_, static_cast<int>(VarType::Multi));
        auto m = ret.data_.m;
        ASSERT_EQ(m->GetCount(), 3);
        ASSERT_EQ(m->GetVars()[0].type_, static_cast<int>(VarType::Int));
        ASSERT_EQ(m->GetVars()[0].data_.i, 30);
        ASSERT_EQ(m->GetVars()[1].type_, static_cast<int>(VarType::Int));
        ASSERT_EQ(m->GetVars()[1].data_.i, 20);
        ASSERT_EQ(m->GetVars()[2].type_, static_cast<int>(VarType::Int));
        ASSERT_EQ(m->GetVars()[2].data_.i, 10);
    });
}

TEST(jitter, string) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileString(s, ReadLuaSource("./jit/test_jitter_string_returns_one.lua"), {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 1);
    });
}

//
TEST(jitter, local_define) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_local_define.lua", {.debug_mode = debug_mode});
        CVar ret;
        Call(s, type, "test", ret);
        ASSERT_EQ(AsVar(ret).Type(), VarType::Nil);
    });
}

TEST(jitter, local_define_with_values) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_local_define_with_value.lua", {.debug_mode = debug_mode});
        bool ret1 = false;
        int ret2 = 0;
        int ret3 = 0;
        std::string ret4;
        CVar ret5;
        Call(s, type, "test1", ret1, true, 2);
        Call(s, type, "test2", ret2, true, 2);
        Call(s, type, "test3", ret3, true, 2);
        Call(s, type, "test4", ret4, true, 2);
        Call(s, type, "test5", ret5, true, 2);
        ASSERT_EQ(ret1, true);
        ASSERT_EQ(ret2, 2);
        ASSERT_EQ(ret3, 1);
        ASSERT_EQ(ret4, "test");
        ASSERT_EQ(AsVar(ret5).Type(), VarType::Nil);
    });
}

//
TEST(jitter, test_assign) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_assign.lua", {.debug_mode = debug_mode});
        int a = 0;
        std::string b;
        Call(s, type, "test1", a, true, 1.1);
        Call(s, type, "test2", b, true, 1.1);
        ASSERT_EQ(a, 1);
        ASSERT_EQ(b, "2");
    });
}

// Variadic assignment (local a, b = ...) is not supported, these tests verify the exception is thrown
TEST(jitter, test_assign_variadic_match) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_assign_variadic.lua", {.debug_mode = debug_mode});
        CVar ret;
        Call(s, type, "run_test", ret);
        ASSERT_EQ(ret.type_, static_cast<int>(VarType::Multi));
        auto m = ret.data_.m;
        ASSERT_EQ(m->GetCount(), 2);
        ASSERT_EQ(m->GetVars()[0].data_.i, 20);
        ASSERT_EQ(m->GetVars()[1].data_.i, 10);
    });
}

TEST(jitter, test_assign_variadic_no_match) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_assign_variadic_no_match.lua", {.debug_mode = debug_mode});
        CVar ret;
        Call(s, type, "run_test", ret);
        ASSERT_EQ(ret.type_, static_cast<int>(VarType::Multi));
        auto m = ret.data_.m;
        ASSERT_EQ(m->GetCount(), 2);
        ASSERT_EQ(m->GetVars()[0].data_.i, 1);
        ASSERT_EQ(m->GetVars()[1].data_.i, 10);
    });
}

TEST(jitter, test_assign_variadic_empty) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_assign_variadic_no_match.lua", {.debug_mode = debug_mode});
        CVar ret;
        Call(s, type, "run_empty_test", ret);
        ASSERT_EQ(ret.type_, static_cast<int>(VarType::Multi));
        auto m = ret.data_.m;
        ASSERT_EQ(m->GetCount(), 2);
        ASSERT_EQ(m->GetVars()[0].data_.i, 1);
        ASSERT_EQ(m->GetVars()[1].type_, static_cast<int>(VarType::Nil));
    });
}

TEST(jitter, test_const_table) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_const_table.lua", {.debug_mode = debug_mode});
        CVar ret;
        Call(s, type, "test", ret);

        ASSERT_EQ(ret.type_, static_cast<int>(VarType::Multi));
        VarMulti *m = ret.data_.m;
        ASSERT_EQ(m->GetCount(), 3);

        auto t1 = TableToVi(s, m->GetVars()[0]);
        ASSERT_EQ(t1->ViGetTableSize(), 10);
        for (int i = 1; i <= 10; ++i) {
            ASSERT_EQ(ViTableGetInt(t1, static_cast<int64_t>(i)), i);
        }

        auto t2 = TableToVi(s, m->GetVars()[1]);
        ASSERT_EQ(t2->ViGetTableSize(), 3);
        ASSERT_EQ(ViTableGetInt(t2, "a"), 1);
        ASSERT_EQ(ViTableGetInt(t2, "b"), 2);
        ASSERT_EQ(ViTableGetInt(t2, "c"), 3);

        auto t3 = TableToVi(s, m->GetVars()[2]);
        ASSERT_EQ(t3->ViGetTableSize(), 5);
        ASSERT_EQ(ViTableGetInt(t3, 1), 1);
        ASSERT_EQ(ViTableGetInt(t3, 2), 3);
        ASSERT_EQ(ViTableGetInt(t3, 3), 5);
        ASSERT_EQ(ViTableGetInt(t3, "b"), 2);
        ASSERT_EQ(ViTableGetInt(t3, "d"), 4);
    });
}

TEST(jitter, test_const_nested_table) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_const_nested_table.lua", {.debug_mode = debug_mode});
        CVar ret;
        Call(s, type, "test", ret);

        auto t = TableToVi(s, ret);
        ASSERT_EQ(t->ViGetType(), VarInterface::Type::TABLE);

        // Get nested "array" table
        VarInterface *t_array = nullptr;
        for (size_t i = 0; i < t->ViGetTableSize(); ++i) {
            auto kv = t->ViGetTableKv(i);
            if (kv.first->ViGetType() == VarInterface::Type::STRING && kv.first->ViGetString() == "array") {
                t_array = kv.second;
                break;
            }
        }
        ASSERT_NE(t_array, nullptr);
        ASSERT_EQ(t_array->ViGetTableSize(), 3);
        ASSERT_EQ(ViTableGetInt(t_array, 1), 1);
        ASSERT_EQ(ViTableGetInt(t_array, 2), 2);
        ASSERT_EQ(ViTableGetInt(t_array, 3), 3);

        // Get nested "map" table
        VarInterface *t_map = nullptr;
        for (size_t i = 0; i < t->ViGetTableSize(); ++i) {
            auto kv = t->ViGetTableKv(i);
            if (kv.first->ViGetType() == VarInterface::Type::STRING && kv.first->ViGetString() == "map") {
                t_map = kv.second;
                break;
            }
        }
        ASSERT_NE(t_map, nullptr);
        ASSERT_EQ(t_map->ViGetTableSize(), 3);
        ASSERT_EQ(ViTableGetInt(t_map, "a"), 1);
        ASSERT_EQ(ViTableGetInt(t_map, "b"), 2);
        ASSERT_EQ(ViTableGetInt(t_map, "c"), 3);
    });
}

// Variadic (...) in table constructors is not supported yet, these tests verify the exception is thrown
TEST(jitter, test_local_table_with_variadic) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_local_table_with_variadic.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "run_test", ret);
        ASSERT_EQ(ret, 30);
    });
}

TEST(jitter, test_local_table_with_variadic_no_end) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_local_table_with_variadic_no_end.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "run_test", ret);
        ASSERT_EQ(ret, 60);
    });
}

TEST(jitter, test_local_table_with_variadic_no_end_replace) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_local_table_with_variadic_no_end_replace.lua", {.debug_mode = debug_mode});
        CVar ret;
        Call(s, type, "run_test", ret);
        ASSERT_EQ(ret.type_, static_cast<int>(VarType::Multi));
        auto m = ret.data_.m;
        ASSERT_EQ(m->GetCount(), 2);
        ASSERT_EQ(m->GetVars()[0].data_.i, 30);
        ASSERT_EQ(m->GetVars()[1].data_.i, 20);
    });
}

TEST(jitter, compile_empty_string) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) { CompileString(s, "", {.debug_mode = debug_mode}); });
}

// Exercises every WalkSyntaxTreePruned branch that is reachable from compilable
// vararg function bodies: FunctionCall+Args, While, Repeat, ElseIfList, ForIn.
TEST(jitter, test_vararg_walk_all_compilable) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_vararg_walk_all_compilable.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 0, 0);
        ASSERT_EQ(ret, 112);
    });
}

TEST(jitter, test_assign_simple_var) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_assign_simple_var.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 0, 1);
        ASSERT_EQ(ret, 1);
    });
}

TEST(jitter, test_const_define_simple_var) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_const_define_simple_var.lua", {.debug_mode = debug_mode});
        int a = 0, b = 0, c = 0;
        Call(s, type, "get_a", a);
        Call(s, type, "get_b", b);
        Call(s, type, "get_c", c);
        ASSERT_EQ(a, 1);
        ASSERT_EQ(b, 1);
        ASSERT_EQ(c, 1);
    });
}

TEST(jitter, test_binop_plus) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_binop_plus.lua", {.debug_mode = debug_mode});
        int ret1 = 0;
        double ret2 = 0;
        Call(s, type, "test1", ret1, 1, 2);
        Call(s, type, "test2", ret2, 1.1, 2.2);
        ASSERT_EQ(ret1, 3);
        ASSERT_NEAR(ret2, 3.3, 0.001);
        ret1 = 0;
        ret2 = 0;
        Call(s, type, "test1", ret1, 1, 2);
        Call(s, type, "test2", ret2, 1.1, 2.2);
        ASSERT_EQ(ret1, 3);
        ASSERT_NEAR(ret2, 3.3, 0.001);
    });
}

TEST(jitter, test_const_binop_plus) {
    FakeluaStateGuard sg;
    EXPECT_NO_THROW(CompileFile(sg.GetState(), "./jit/test_const_binop_plus.lua", {.debug_mode = true}));
}

TEST(jitter, test_binop_minus) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_binop_minus.lua", {.debug_mode = debug_mode});
        int ret1 = 0;
        double ret2 = 0;
        Call(s, type, "test1", ret1, 1, 2);
        Call(s, type, "test2", ret2, 2, 1.2);
        ASSERT_EQ(ret1, -1);
        ASSERT_NEAR(ret2, 0.8, 0.001);
        ret1 = 0;
        ret2 = 0;
        Call(s, type, "test1", ret1, 1, 2);
        Call(s, type, "test2", ret2, 2, 1.2);
        ASSERT_EQ(ret1, -1);
        ASSERT_NEAR(ret2, 0.8, 0.001);
    });
}

TEST(jitter, test_const_binop_minus) {
    FakeluaStateGuard sg;
    EXPECT_NO_THROW(CompileFile(sg.GetState(), "./jit/test_const_binop_minus.lua", {.debug_mode = true}));
}

TEST(jitter, test_binop_star) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_binop_star.lua", {.debug_mode = debug_mode});
        int ret1 = 0;
        double ret2 = 0;
        Call(s, type, "test1", ret1, 1, 2);
        Call(s, type, "test2", ret2, 2, 1.2);
        ASSERT_EQ(ret1, 4);
        ASSERT_NEAR(ret2, 1.4, 0.001);
        ret1 = 0;
        ret2 = 0;
        Call(s, type, "test1", ret1, 1, 2);
        Call(s, type, "test2", ret2, 2, 1.2);
        ASSERT_EQ(ret1, 4);
        ASSERT_NEAR(ret2, 1.4, 0.001);
    });
}

TEST(jitter, test_const_binop_star) {
    FakeluaStateGuard sg;
    EXPECT_NO_THROW(CompileFile(sg.GetState(), "./jit/test_const_binop_star.lua", {.debug_mode = true}));
}

TEST(jitter, test_empty_return) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_empty_return.lua", {.debug_mode = debug_mode});
        CVar ret;
        Call(s, type, "test", ret);
        ASSERT_EQ(AsVar(ret).Type(), VarType::Nil);
    });
}

TEST(jitter, test_empty_func_no_return) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_empty_func_no_return.lua", {.debug_mode = debug_mode});
        CVar ret;
        Call(s, type, "test", ret);
        ASSERT_EQ(AsVar(ret).Type(), VarType::Nil);
    });
}

TEST(jitter, test_binop_slash) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_binop_slash.lua", {.debug_mode = debug_mode});
        double ret1 = 0;
        double ret2 = 0;
        Call(s, type, "test1", ret1, 1, 2);
        Call(s, type, "test2", ret2, 2.4, 1.2);
        ASSERT_NEAR(ret1, 2.5, 0.001);
        ASSERT_NEAR(ret2, 1, 0.001);
        ret1 = 0;
        ret2 = 0;
        Call(s, type, "test1", ret1, 1, 2);
        Call(s, type, "test2", ret2, 2.4, 1.2);
        ASSERT_NEAR(ret1, 2.5, 0.001);
        ASSERT_NEAR(ret2, 1, 0.001);
    });
}

TEST(jitter, test_const_binop_slash) {
    FakeluaStateGuard sg;
    EXPECT_NO_THROW(CompileFile(sg.GetState(), "./jit/test_const_binop_slash.lua", {.debug_mode = true}));
}

TEST(jitter, test_binop_double_slash) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_binop_double_slash.lua", {.debug_mode = debug_mode});
        int ret1 = 0;
        double ret2 = 0;
        Call(s, type, "test1", ret1, 3, 2);
        Call(s, type, "test2", ret2, 2.4, 1.2);
        ASSERT_EQ(ret1, 3);
        ASSERT_NEAR(ret2, 1.0, 0.001);
    });
}

TEST(jitter, test_const_binop_double_slash) {
    FakeluaStateGuard sg;
    EXPECT_NO_THROW(CompileFile(sg.GetState(), "./jit/test_const_binop_double_slash.lua", {.debug_mode = true}));
}

TEST(jitter, test_binop_pow) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_binop_pow.lua", {.debug_mode = debug_mode});
        double ret1 = 0;
        double ret2 = 0;
        Call(s, type, "test1", ret1, 3, 2);
        Call(s, type, "test2", ret2, 2.4, 1.2);
        ASSERT_NEAR(ret1, 11, 0.001);
        ASSERT_NEAR(ret2, 1.859258955601, 0.001);
    });
}

TEST(jitter, test_const_binop_pow) {
    FakeluaStateGuard sg;
    EXPECT_NO_THROW(CompileFile(sg.GetState(), "./jit/test_const_binop_pow.lua", {.debug_mode = true}));
}

TEST(jitter, test_binop_mod) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_binop_mod.lua", {.debug_mode = debug_mode});
        int ret1 = 0;
        double ret2 = 0;
        Call(s, type, "test1", ret1, 3, 2);
        Call(s, type, "test2", ret2, 2.4, 1.2);
        ASSERT_EQ(ret1, 3);
        ASSERT_NEAR(ret2, -1.0, 0.001);
    });
}

TEST(jitter, test_const_binop_mod) {
    FakeluaStateGuard sg;
    EXPECT_NO_THROW(CompileFile(sg.GetState(), "./jit/test_const_binop_mod.lua", {.debug_mode = true}));
}

TEST(jitter, test_binop_bitand) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_binop_bitand.lua", {.debug_mode = debug_mode});
        int ret1 = 0;
        int ret2 = 0;
        Call(s, type, "test1", ret1, 3, 2);
        Call(s, type, "test2", ret2, 4, 12);
        ASSERT_EQ(ret1, 0);
        ASSERT_EQ(ret2, 0);
    });
}

TEST(jitter, test_const_binop_bitand) {
    FakeluaStateGuard sg;
    EXPECT_NO_THROW(CompileFile(sg.GetState(), "./jit/test_const_binop_bitand.lua", {.debug_mode = true}));
}

TEST(jitter, test_binop_xor) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_binop_xor.lua", {.debug_mode = debug_mode});
        int ret1 = 0;
        int ret2 = 0;
        Call(s, type, "test1", ret1, 3, 2);
        Call(s, type, "test2", ret2, 4, 12);
        ASSERT_EQ(ret1, 7);
        ASSERT_EQ(ret2, 15);
    });
}

TEST(jitter, test_const_binop_xor) {
    FakeluaStateGuard sg;
    EXPECT_NO_THROW(CompileFile(sg.GetState(), "./jit/test_const_binop_xor.lua", {.debug_mode = true}));
}

TEST(jitter, test_binop_bitor) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_binop_bitor.lua", {.debug_mode = debug_mode});
        int ret1 = 0;
        int ret2 = 0;
        Call(s, type, "test1", ret1, 3, 2);
        Call(s, type, "test2", ret2, 4, 12);
        ASSERT_EQ(ret1, 7);
        ASSERT_EQ(ret2, 15);
    });
}

TEST(jitter, test_const_binop_bitor) {
    FakeluaStateGuard sg;
    EXPECT_NO_THROW(CompileFile(sg.GetState(), "./jit/test_const_binop_bitor.lua", {.debug_mode = true}));
}

TEST(jitter, test_binop_right_shift) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_binop_right_shift.lua", {.debug_mode = debug_mode});
        int ret1 = 0;
        int ret2 = 0;
        Call(s, type, "test1", ret1, 3, 2);
        Call(s, type, "test2", ret2, 4, 12);
        ASSERT_EQ(ret1, 1);
        ASSERT_EQ(ret2, 0);
    });
}

TEST(jitter, test_const_binop_right_shift) {
    FakeluaStateGuard sg;
    EXPECT_NO_THROW(CompileFile(sg.GetState(), "./jit/test_const_binop_right_shift.lua", {.debug_mode = true}));
}

TEST(jitter, test_binop_left_shift) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_binop_left_shift.lua", {.debug_mode = debug_mode});
        int ret1 = 0;
        int ret2 = 0;
        Call(s, type, "test1", ret1, 3, 2);
        Call(s, type, "test2", ret2, 4, 12);
        ASSERT_EQ(ret1, 20);
        ASSERT_EQ(ret2, 8192);
    });
}

TEST(jitter, test_const_binop_left_shift) {
    FakeluaStateGuard sg;
    EXPECT_NO_THROW(CompileFile(sg.GetState(), "./jit/test_const_binop_left_shift.lua", {.debug_mode = true}));
}

// Lua 5.4: 移位量 >= 64 时结果为 0
TEST(jitter, test_binop_left_shift_overflow) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_binop_left_shift_overflow.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, -1, 64);
        ASSERT_EQ(ret, 0);
        Call(s, type, "test", ret, -1, 100);
        ASSERT_EQ(ret, 0);
        Call(s, type, "test", ret, -1, -64);
        ASSERT_EQ(ret, 0);
        // 位移 63 不是溢出，仍应正常工作
        Call(s, type, "test", ret, 1, 63);
        ASSERT_EQ(ret, static_cast<int>(static_cast<int64_t>(1LL << 63)));
    });
}

TEST(jitter, test_binop_right_shift_overflow) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_binop_right_shift_overflow.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, -1, 64);
        ASSERT_EQ(ret, 0);
        Call(s, type, "test", ret, -1, 100);
        ASSERT_EQ(ret, 0);
        Call(s, type, "test", ret, -1, -64);
        ASSERT_EQ(ret, 0);
    });
}

TEST(jitter, test_binop_concat) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_binop_concat.lua", {.debug_mode = debug_mode});
        std::string ret;
        Call(s, type, "test", ret, 3, 1.2, "true", "test");
        ASSERT_EQ(ret, "31.2truetest");
    });
}

TEST(jitter, test_const_binop_concat) {
    FakeluaStateGuard sg;
    EXPECT_NO_THROW(CompileFile(sg.GetState(), "./jit/test_const_binop_concat.lua", {.debug_mode = true}));
}

TEST(jitter, test_binop_less) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_binop_less.lua", {.debug_mode = debug_mode});
        bool ret1 = false;
        bool ret2 = false;
        Call(s, type, "test1", ret1, 3, 1.2);
        Call(s, type, "test2", ret2, 1, 10);
        ASSERT_FALSE(ret1);
        ASSERT_TRUE(ret2);
    });
}

TEST(jitter, test_const_binop_less) {
    FakeluaStateGuard sg;
    EXPECT_NO_THROW(CompileFile(sg.GetState(), "./jit/test_const_binop_less.lua", {.debug_mode = true}));
}

TEST(jitter, test_binop_less_equal) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_binop_less_equal.lua", {.debug_mode = debug_mode});
        bool ret1 = false;
        bool ret2 = false;
        Call(s, type, "test1", ret1, 3, 1.2);
        Call(s, type, "test2", ret2, 10, 10);
        ASSERT_FALSE(ret1);
        ASSERT_TRUE(ret2);
    });
}

TEST(jitter, test_const_binop_less_equal) {
    FakeluaStateGuard sg;
    EXPECT_NO_THROW(CompileFile(sg.GetState(), "./jit/test_const_binop_less_equal.lua", {.debug_mode = true}));
}

TEST(jitter, test_binop_more) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_binop_more.lua", {.debug_mode = debug_mode});
        bool ret1 = false;
        bool ret2 = false;
        Call(s, type, "test1", ret1, 3, 1.2);
        Call(s, type, "test2", ret2, 1, 10);
        ASSERT_TRUE(ret1);
        ASSERT_FALSE(ret2);
    });
}

TEST(jitter, test_const_binop_more) {
    FakeluaStateGuard sg;
    EXPECT_NO_THROW(CompileFile(sg.GetState(), "./jit/test_const_binop_more.lua", {.debug_mode = true}));
}

TEST(jitter, test_binop_more_equal) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_binop_more_equal.lua", {.debug_mode = debug_mode});
        bool ret1 = false;
        bool ret2 = false;
        Call(s, type, "test1", ret1, 1, 1.2);
        Call(s, type, "test2", ret2, 10, 10);
        ASSERT_FALSE(ret1);
        ASSERT_TRUE(ret2);
    });
}

TEST(jitter, test_const_binop_more_equal) {
    FakeluaStateGuard sg;
    EXPECT_NO_THROW(CompileFile(sg.GetState(), "./jit/test_const_binop_more_equal.lua", {.debug_mode = true}));
}

TEST(jitter, test_binop_equal) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_binop_equal.lua", {.debug_mode = debug_mode});
        bool ret1 = false;
        bool ret2 = false;
        Call(s, type, "test1", ret1, 1, 1.2);
        Call(s, type, "test2", ret2, "10", "10");
        ASSERT_FALSE(ret1);
        ASSERT_TRUE(ret2);
    });
}

TEST(jitter, test_const_binop_equal) {
    FakeluaStateGuard sg;
    EXPECT_NO_THROW(CompileFile(sg.GetState(), "./jit/test_const_binop_equal.lua", {.debug_mode = true}));
}

TEST(jitter, test_binop_not_equal) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_binop_not_equal.lua", {.debug_mode = debug_mode});
        bool ret1 = false;
        bool ret2 = false;
        Call(s, type, "test1", ret1, 1, 1.2);
        Call(s, type, "test2", ret2, "10", "10");
        ASSERT_TRUE(ret1);
        ASSERT_FALSE(ret2);
    });
}

TEST(jitter, test_const_binop_not_equal) {
    FakeluaStateGuard sg;
    EXPECT_NO_THROW(CompileFile(sg.GetState(), "./jit/test_const_binop_not_equal.lua", {.debug_mode = true}));
}

TEST(jitter, test_binop_and) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_binop_and.lua", {.debug_mode = debug_mode});
        float ret1 = 0;
        CVar ret2 = {};
        Call(s, type, "test1", ret1, 1, 1.2);
        Call(s, type, "test2", ret2, nullptr, "10");
        ASSERT_NEAR(ret1, 1.2, 0.001);
        ASSERT_EQ(AsVar(ret2).Type(), VarType::Nil);
    });
}

TEST(jitter, test_binop_and_bool) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_binop_and_bool.lua", {.debug_mode = debug_mode});
        bool ret1 = false;
        bool ret2 = false;
        Call(s, type, "test1", ret1, true, false);
        Call(s, type, "test2", ret2, true, false);
        ASSERT_FALSE(ret1);
        ASSERT_TRUE(ret2);
    });
}

TEST(jitter, test_binop_and_or) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_binop_and_or.lua", {.debug_mode = debug_mode});
        int ret1 = 0;
        float ret2 = 0;
        Call(s, type, "test1", ret1, 1, 2, 3);
        Call(s, type, "test2", ret2, nullptr, 2, 3);
        ASSERT_EQ(ret1, 3);
        ASSERT_EQ(ret2, 4);
    });
}

TEST(jitter, test_const_binop_and) {
    FakeluaStateGuard sg;
    EXPECT_NO_THROW(CompileFile(sg.GetState(), "./jit/test_const_binop_and.lua", {.debug_mode = true}));
}

TEST(jitter, test_binop_or) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_binop_or.lua", {.debug_mode = debug_mode});
        int ret1 = 0;
        int ret2 = 0;
        Call(s, type, "test1", ret1, 1, 1.2);
        Call(s, type, "test2", ret2, nullptr, 10);
        ASSERT_EQ(ret1, 3);
        ASSERT_EQ(ret2, 9);
    });
}

TEST(jitter, test_const_binop_or) {
    FakeluaStateGuard sg;
    EXPECT_NO_THROW(CompileFile(sg.GetState(), "./jit/test_const_binop_or.lua", {.debug_mode = true}));
}

TEST(jitter, test_unop_minus) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_unop_minus.lua", {.debug_mode = debug_mode});
        float ret = 0;
        Call(s, type, "test", ret, 2, 2.2);
        ASSERT_NEAR(ret, -3.4, 0.001);
    });
}

TEST(jitter, test_const_unop_minus) {
    FakeluaStateGuard sg;
    EXPECT_NO_THROW(CompileFile(sg.GetState(), "./jit/test_const_unop_minus.lua", {.debug_mode = true}));
}

TEST(jitter, test_unop_not) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_unop_not.lua", {.debug_mode = debug_mode});
        bool ret1 = false;
        bool ret2 = false;
        Call(s, type, "test1", ret1, 2);
        Call(s, type, "test2", ret2, nullptr);
        ASSERT_FALSE(ret1);
        ASSERT_TRUE(ret2);
    });
}

TEST(jitter, test_const_unop_not) {
    FakeluaStateGuard sg;
    EXPECT_NO_THROW(CompileFile(sg.GetState(), "./jit/test_const_unop_not.lua", {.debug_mode = true}));
}

TEST(jitter, test_unop_len) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_unop_len.lua", {.debug_mode = debug_mode});
        int ret1 = 0;
        int ret2 = 0;
        Call(s, type, "test1", ret1, "abc");
        Call(s, type, "test2", ret2, "123");
        ASSERT_EQ(ret1, 3);
        ASSERT_EQ(ret2, 3);
    });
}

TEST(jitter, test_const_unop_len) {
    FakeluaStateGuard sg;
    EXPECT_NO_THROW(CompileFile(sg.GetState(), "./jit/test_const_unop_len.lua", {.debug_mode = true}));
}

TEST(jitter, test_unop_bitnot) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_unop_bitnot.lua", {.debug_mode = debug_mode});
        int ret1 = 0;
        int ret2 = 0;
        Call(s, type, "test1", ret1, 123);
        Call(s, type, "test2", ret2, -123);
        ASSERT_EQ(ret1, -124);
        ASSERT_EQ(ret2, 122);
    });
}

TEST(jitter, test_const_unop_bitnot) {
    FakeluaStateGuard sg;
    EXPECT_NO_THROW(CompileFile(sg.GetState(), "./jit/test_const_unop_bitnot.lua", {.debug_mode = true}));
}

//
TEST(jitter, test_local_func_call) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_local_func_call.lua", {.debug_mode = debug_mode});
        bool ret = false;
        Call(s, type, "test", ret, 2, 1);
        ASSERT_TRUE(ret);
        Call(s, type, "test", ret, 1, 2);
        ASSERT_FALSE(ret);
    });
}

TEST(jitter, test_global_func_call) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_global_func_call.lua", {.debug_mode = debug_mode});
        bool ret = false;
        Call(s, type, "test", ret, 2, 1);
        ASSERT_TRUE(ret);
    });
}

TEST(jitter, test_other_func_call) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_other_func_call_inner.lua", {.debug_mode = debug_mode});
        CompileFile(s, "./jit/test_other_func_call.lua", {.debug_mode = debug_mode});
        bool ret = false;
        Call(s, type, "test", ret, 2, 1);
        ASSERT_TRUE(ret);
        Call(s, type, "test", ret, 1, 2);
        ASSERT_FALSE(ret);
    });
}

TEST(jitter, test_assign_table_var) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_assign_table_var.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, std::string("key"), 42);
        ASSERT_EQ(ret, 42);
        Call(s, type, "test", ret, 1, 99);
        ASSERT_EQ(ret, 99);
    });
}

TEST(jitter, test_do_block) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_do_block.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, true, 1.1);
        ASSERT_EQ(ret, 1);
    });
}

TEST(jitter, test_while) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_while.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 1, "a");
        ASSERT_EQ(ret, 3);
        std::string ret2;
        Call(s, type, "test2", ret2, 1, "a");
        ASSERT_EQ(ret2, "a22");
    });
}

TEST(jitter, test_repeat) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_repeat.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 1, std::string("a"));
        ASSERT_EQ(ret, 3);
        std::string ret2;
        Call(s, type, "test2", ret2, 1, std::string("a"));
        ASSERT_EQ(ret2, "a22");
    });
}

TEST(jitter, test_while_double) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_while_double.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 3, 4);
        ASSERT_EQ(ret, 18);
    });
}

TEST(jitter, test_repeat_double) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_repeat_double.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 4, 3);
        ASSERT_EQ(ret, 18);
    });
}

//
TEST(jitter, test_if) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_if.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5, 6);
        ASSERT_EQ(ret, 4);
        Call(s, type, "test", ret, 5, 2);
        ASSERT_EQ(ret, 3);
        Call(s, type, "test", ret, 3, 2);
        ASSERT_EQ(ret, 2);
        Call(s, type, "test", ret, 0, 2);
        ASSERT_EQ(ret, 0);
    });
}

TEST(jitter, test_if_simple) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_if_simple.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5, 6);
        ASSERT_EQ(ret, 4);
        Call(s, type, "test", ret, 0, 2);
        ASSERT_EQ(ret, 0);
    });
}

TEST(jitter, test_if_elseif) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_if_elseif.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5, 5);
        ASSERT_EQ(ret, 4);
        Call(s, type, "test", ret, 4, 3);
        ASSERT_EQ(ret, 3);
        Call(s, type, "test", ret, 3, 2);
        ASSERT_EQ(ret, 2);
        Call(s, type, "test", ret, 2, 1);
        ASSERT_EQ(ret, 1);
        Call(s, type, "test", ret, 0, 0);
        ASSERT_EQ(ret, 0);
    });
}

TEST(jitter, test_if_elseif_normal) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_if_elseif_normal.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5, 5);
        ASSERT_EQ(ret, 4);
        Call(s, type, "test", ret, 4, 3);
        ASSERT_EQ(ret, 3);
        Call(s, type, "test", ret, 3, 2);
        ASSERT_EQ(ret, 2);
        Call(s, type, "test", ret, 2, 1);
        ASSERT_EQ(ret, 1);
        Call(s, type, "test", ret, 0, 0);
        ASSERT_EQ(ret, 0);
    });
}

TEST(jitter, test_if_elseif_return) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_if_elseif_return.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5, 5);
        ASSERT_EQ(ret, 4);
        Call(s, type, "test", ret, 4, 3);
        ASSERT_EQ(ret, 3);
        Call(s, type, "test", ret, 3, 2);
        ASSERT_EQ(ret, 2);
        Call(s, type, "test", ret, 2, 1);
        ASSERT_EQ(ret, 1);
        Call(s, type, "test", ret, 0, 0);
        ASSERT_EQ(ret, 0);
    });
}

TEST(jitter, test_if_else) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_if_else.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5, 6);
        ASSERT_EQ(ret, 4);
        Call(s, type, "test", ret, 0, 2);
        ASSERT_EQ(ret, 0);
    });
}

TEST(jitter, test_while_return) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_while_return.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 4, 4);
        ASSERT_EQ(ret, 4);
        Call(s, type, "test", ret, 2, 4);
        ASSERT_EQ(ret, 2);
    });
}

TEST(jitter, test_repeat_return) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_repeat_return.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 4, 4);
        ASSERT_EQ(ret, 4);
    });
}

TEST(jitter, test_while_break) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_while_break.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 4, 4);
        ASSERT_EQ(ret, 11);
    });
}

TEST(jitter, test_repeat_break) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_repeat_break.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 4, 4);
        ASSERT_EQ(ret, 11);
    });
}

TEST(jitter, test_while_if_return) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_while_if_return.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 3, 4);
        ASSERT_EQ(ret, 3);
        Call(s, type, "test", ret, 4, 4);
        ASSERT_EQ(ret, 4);
    });
}

TEST(jitter, test_repeat_if_return) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_repeat_if_return.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 3, 4);
        ASSERT_EQ(ret, 3);
        Call(s, type, "test", ret, 4, 4);
        ASSERT_EQ(ret, 4);
    });
}

TEST(jitter, test_for_loop) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_for_loop.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 3, 5);
        ASSERT_EQ(ret, 8);
    });
}

TEST(jitter, test_for_loop_default) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_for_loop_default.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 3, 5);
        ASSERT_EQ(ret, 12);
    });
}

TEST(jitter, test_for_loop_return) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_for_loop_return.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 3, 3);
        ASSERT_EQ(ret, 3);
        Call(s, type, "test", ret, 4, 3);
        ASSERT_EQ(ret, 0);
    });
}

TEST(jitter, test_while_just_break) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_while_just_break.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 3, 4);
        ASSERT_EQ(ret, 4);
        Call(s, type, "test", ret, 5, 4);
        ASSERT_EQ(ret, 5);
    });
}

TEST(jitter, test_repeat_just_break) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_repeat_just_break.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 3, 4);
        ASSERT_EQ(ret, 4);
        Call(s, type, "test", ret, 5, 4);
        ASSERT_EQ(ret, 4);
    });
}

TEST(jitter, test_for_loop_double) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_for_loop_double.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 3, 5);
        ASSERT_EQ(ret, 21);
    });
}

TEST(jitter, test_for_loop_break) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_for_loop_break.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 3, 5);
        ASSERT_EQ(ret, 4);
    });
}

TEST(jitter, test_for_loop_if_return) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_for_loop_if_return.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 3, 5);
        ASSERT_EQ(ret, 3);
        Call(s, type, "test", ret, 6, 10);
        ASSERT_EQ(ret, 10);
    });
}

TEST(jitter, test_for_loop_just_break) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_for_loop_just_break.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 3, 5);
        ASSERT_EQ(ret, 5);
        Call(s, type, "test", ret, 5, 3);
        ASSERT_EQ(ret, 5);
    });
}

TEST(jitter, test_for_in) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_for_in.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 3, 4);
        ASSERT_EQ(ret, 32);
    });
}

TEST(jitter, test_for_in_double) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_for_in_double.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 3, 4);
        ASSERT_EQ(ret, 320);
    });
}

TEST(jitter, test_for_in_break) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_for_in_break.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 3, 4);
        ASSERT_EQ(ret, 30);
    });
}

TEST(jitter, test_for_in_if_return) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_for_in_if_return.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 3, 4);
        ASSERT_EQ(ret, 3);
        Call(s, type, "test", ret, 5, 4);
        ASSERT_EQ(ret, 4);
    });
}

TEST(jitter, test_for_in_just_break) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_for_in_just_break.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 3, 4);
        ASSERT_EQ(ret, 3);
    });
}

TEST(jitter, test_for_in_return) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_for_in_return.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 3, 4);
        ASSERT_EQ(ret, 3);
    });
}

TEST(jitter, test_for_in_return_fallback) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_for_in_return_fallback.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 3, 4);
        ASSERT_EQ(ret, 0);
    });
}

//
//
TEST(jitter, test_local_func_call_table_construct) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_local_func_call_table_construct.lua", {.debug_mode = debug_mode});
        bool ret = false;
        Call(s, type, "test", ret, 2, 1);
        ASSERT_TRUE(ret);
        Call(s, type, "test", ret, 1, 2);
        ASSERT_FALSE(ret);
    });
}

TEST(jitter, test_local_func_call_string) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_local_func_call_string.lua", {.debug_mode = debug_mode});
        std::string ret;
        Call(s, type, "test", ret, 2, 1);
        ASSERT_EQ(ret, "test_test");
    });
}

// Dynamic function call via local variable: compiles successfully, but will naturally
// fail at runtime since the local variable name "c" is used as the literal function name.
TEST(jitter, test_var_func_call) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) { CompileFile(s, "./jit/test_var_func_call.lua", {.debug_mode = debug_mode}); });
}

TEST(jitter, test_empty_func_call) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_empty_func_call.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 2, 2);
        ASSERT_EQ(ret, 1);
    });
}

TEST(jitter, test_table_get_set) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_table_get_set.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 1, 2);
        ASSERT_EQ(ret, 3);
    });
}

TEST(jitter, test_table_stringid_dynamic_get) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_table_stringid_dynamic_get.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, std::string("abc"));
        ASSERT_EQ(ret, 11);
    });
}

TEST(jitter, test_table_stringid_dynamic_set) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_table_stringid_dynamic_set.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, std::string("abc"), 99);
        ASSERT_EQ(ret, 99);
    });
}

TEST(jitter, test_table_float_int_key_alias_set) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_table_float_int_key_alias_set.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 5);
    });
}

TEST(jitter, test_table_float_int_key_alias_get) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_table_float_int_key_alias_get.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 7);
    });
}

TEST(jitter, test_table_empty_get) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_table_empty_get.lua", {.debug_mode = debug_mode});
        CVar ret = {};
        Call(s, type, "test", ret);
        ASSERT_EQ(AsVar(ret).Type(), VarType::Nil);
    });
}

TEST(jitter, test_table_quick_delete) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_table_quick_delete.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 3);
    });
}

TEST(jitter, test_table_hash_delete_head) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_table_hash_delete_head.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 170);
    });
}

TEST(jitter, test_table_hash_delete_chain) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_table_hash_delete_chain.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 10);
    });
}

// Bug 4: Int and Float with equal mathematical value must compare as equal in JIT code.
TEST(jitter, test_binop_equal_int_float) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_binop_equal_int_float.lua", {.debug_mode = debug_mode});
        bool eq = false;
        // 1 (int) == 1.0 (float) -> true
        Call(s, type, "test_int_eq_float", eq, 1, 1.0);
        ASSERT_TRUE(eq);
        // 1.0 (float) == 1 (int) -> true
        eq = false;
        Call(s, type, "test_float_eq_int", eq, 1.0, 1);
        ASSERT_TRUE(eq);
        // 1 (int) == 1.5 (float) -> false
        eq = true;
        Call(s, type, "test_int_neq_float", eq, 1, 1.5);
        ASSERT_FALSE(eq);
    });
}

// Bug 5: Two multi-assign statements on the same source line must not generate
// duplicate temp variable names, causing compile errors.
TEST(jitter, test_assign_same_line_multi) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_assign_same_line_multi.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 10);// 1 + 2 + 3 + 4 = 10
    });
}

// Float for-loop: exercises the typed_float_for code path in CompileStmtForLoop.
// begin=1.0, end=2.0, step=0.5 => iterations at 1.0, 1.5, 2.0 => sum = 4.5
TEST(jitter, test_for_loop_float) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_for_loop_float.lua", {.debug_mode = debug_mode});
        double ret = 0.0;
        Call(s, type, "test", ret);
        ASSERT_DOUBLE_EQ(ret, 4.5);
    });
}

// Unary minus applied to a float parameter: exercises the float branch of
// CompileExp for unary minus (UnopMinus on a float Var).
TEST(jitter, test_unop_minus_float) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_unop_minus_float.lua", {.debug_mode = debug_mode});
        double ret = 0.0;
        Call(s, type, "test", ret, 3.5);
        ASSERT_DOUBLE_EQ(ret, -3.5);
    });
}

// T_DYNAMIC subtraction: operands from table lookups are T_DYNAMIC,
// exercises OpSub in CompileBinop CVar path (c_gen.cpp).
TEST(jitter, test_dynamic_arith_sub) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_dynamic_arith_sub.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 10, 3);
        ASSERT_EQ(ret, 7);
    });
}

// T_DYNAMIC division: operands from table lookups are T_DYNAMIC,
// exercises OpDiv in CompileBinop CVar path (c_gen.cpp).
TEST(jitter, test_dynamic_arith_div) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_dynamic_arith_div.lua", {.debug_mode = debug_mode});
        double ret = 0.0;
        Call(s, type, "test", ret, 8.0, 2.0);
        ASSERT_DOUBLE_EQ(ret, 4.0);
    });
}

// T_DYNAMIC floor division: operands from table lookups are T_DYNAMIC,
// exercises OpFloorDiv in CompileBinop CVar path (c_gen.cpp).
TEST(jitter, test_dynamic_arith_floor_div) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_dynamic_arith_floor_div.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 8, 3);
        ASSERT_EQ(ret, 2);
    });
}

// T_DYNAMIC power: operands from table lookups are T_DYNAMIC,
// exercises OpPow in CompileBinop CVar path (c_gen.cpp).
TEST(jitter, test_dynamic_arith_pow) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_dynamic_arith_pow.lua", {.debug_mode = debug_mode});
        double ret = 0.0;
        Call(s, type, "test", ret, 2.0, 3.0);
        ASSERT_DOUBLE_EQ(ret, 8.0);
    });
}

// T_DYNAMIC bitwise AND: operands from table lookups are T_DYNAMIC,
// exercises OpBitAnd in CompileBinop CVar path (c_gen.cpp).
TEST(jitter, test_dynamic_arith_bitand) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_dynamic_arith_bitand.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 12, 10);
        ASSERT_EQ(ret, 8);
    });
}

// T_DYNAMIC bitwise OR: operands from table lookups are T_DYNAMIC,
// exercises OpBitOr in CompileBinop CVar path (c_gen.cpp).
TEST(jitter, test_dynamic_arith_bitor) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_dynamic_arith_bitor.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 12, 10);
        ASSERT_EQ(ret, 14);
    });
}

// T_DYNAMIC bitwise XOR: operands from table lookups are T_DYNAMIC,
// exercises OpBitXor in CompileBinop CVar path (c_gen.cpp).
TEST(jitter, test_dynamic_arith_bitxor) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_dynamic_arith_bitxor.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 12, 10);
        ASSERT_EQ(ret, 6);
    });
}

// T_DYNAMIC right shift: operands from table lookups are T_DYNAMIC,
// exercises OpRightShift in CompileBinop CVar path (c_gen.cpp).
TEST(jitter, test_dynamic_arith_rshift) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_dynamic_arith_rshift.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 8, 1);
        ASSERT_EQ(ret, 4);
    });
}

// T_DYNAMIC left shift: operands from table lookups are T_DYNAMIC,
// exercises OpLeftShift in CompileBinop CVar path (c_gen.cpp).
TEST(jitter, test_dynamic_arith_lshift) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_dynamic_arith_lshift.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 2, 3);
        ASSERT_EQ(ret, 16);
    });
}

// Untyped for loop with explicit dynamic step: helper() returns T_DYNAMIC,
// so the step expression is not typed. This exercises c_gen.cpp lines 2011-2012
// (the ExpStep != nullptr path in the CVar for-loop). Iterations: 1,3,5,7,9 => 5.
TEST(jitter, test_for_loop_dynamic_step) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_for_loop_dynamic_step.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 5);
    });
}

// Dynamic for-loop with step=0 via a function call: the step cannot be known at
// compile time so a runtime guard is emitted in the generated C code.  TCC-compiled
// code cannot propagate C++ exceptions back through its frames, so the runtime error
// cannot be caught in a unit test.  This test verifies only that the Lua code
// compiles without error.
TEST(jitter, test_for_loop_zero_step_dynamic) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) { EXPECT_NO_THROW(CompileFile(s, "./jit/test_for_loop_zero_step_dynamic.lua", {.debug_mode = debug_mode})); });
}

// ForIn with only 1 loop variable (key only, no value variable).
// Exercises c_gen.cpp CompileStmtForIn lines 2138-2142 (dummy val path).
// Keys 1+2+3 = 6.
TEST(jitter, test_for_in_key_only) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_for_in_key_only.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 10, 20);
        ASSERT_EQ(ret, 6);
    });
}

// T_DYNAMIC unary minus: exercises OpUnaryMinus in CompileExp CVar path
// (c_gen.cpp line 2497). x is a T_DYNAMIC table lookup; -x uses OpUnaryMinus.
// -(10) = -10.
TEST(jitter, test_dynamic_unop_minus) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_dynamic_unop_minus.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 10);
        ASSERT_EQ(ret, -10);
    });
}

// Typed-int for-loop: loop variable i shadowed by local i inside the body.
// Without the fix, the generated C would have two declarations of i in the
// same scope, causing a compilation error.
// i=1: inner_i=2; i=2: inner_i=4; i=3: inner_i=6  => sum=12
TEST(jitter, test_for_loop_shadow_local) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_for_loop_shadow_local.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 3);
        ASSERT_EQ(ret, 12);
    });
}

// Typed-float for-loop: loop variable i shadowed by local i inside the body.
// i=1.0: inner_i=1.5; i=2.0: inner_i=2.5; i=3.0: inner_i=3.5  => sum=7.5
TEST(jitter, test_for_loop_float_shadow_local) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_for_loop_float_shadow_local.lua", {.debug_mode = debug_mode});
        double ret = 0.0;
        Call(s, type, "test", ret);
        ASSERT_DOUBLE_EQ(ret, 7.5);
    });
}

// Dynamic for-loop (step from helper() forces CVar path): loop variable i
// shadowed by local i inside the body.
// i=1,3,5 (step=2); inner_i=2,6,10  => sum=18
TEST(jitter, test_for_loop_dynamic_shadow_local) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_for_loop_dynamic_shadow_local.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 18);
    });
}

// Dynamic numeric for-loop with an integer start and a float step: the CVar
// loop path rewrites each control CVar to float from its own previous value.
// a=1, b=3, c=0.5 => 1+1.5+2+2.5+3 = 10; a=3, b=1, c=-0.5 => 3+2.5+2+1.5+1 = 10
TEST(jitter, test_for_loop_dynamic_int_start_float_step) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_for_loop_dynamic_int_start_float_step.lua", {.debug_mode = debug_mode});
        double ret = 0.0;
        Call(s, type, "test_int_start_float_step", ret);
        ASSERT_DOUBLE_EQ(ret, 10.0);
        Call(s, type, "test_int_start_negative_float_step", ret);
        ASSERT_DOUBLE_EQ(ret, 10.0);
    });
}

// For-in loop: loop variable k shadowed by local k inside the body.
// t={10,20,30}; k=1,2,3; inner_k=2,4,6  => sum=12
TEST(jitter, test_for_in_shadow_local) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_for_in_shadow_local.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret);
        ASSERT_EQ(ret, 12);
    });
}

TEST(jitter, test_table_zero_key) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_table_zero_key.lua", {.debug_mode = debug_mode});
        CVar ret;
        Call(s, type, "test", ret);
        auto t = TableToVi(s, ret);
        ASSERT_EQ(t->ViGetTableSize(), 1);
        ASSERT_EQ(ViTableGetInt(t, 0), 100);
    });
}

TEST(jitter, test_table_construct) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_table_construct.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test_table_construct", ret);
        ASSERT_EQ(ret, 6);
    });
}

TEST(jitter, test_math_specializations) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_math_specializations.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test_math_specializations", ret, -5);
        ASSERT_EQ(ret, 6);
    });
}

TEST(jitter, test_bitwise_float) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_bitwise_float.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_bitwise_float", ret, 5.0);
        ASSERT_EQ(ret, 1);
    });
}

TEST(jitter, test_bitnot_float) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_bitnot_float.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_bitnot_float", ret, 5.0);
        ASSERT_EQ(ret, ~5);
    });
}

TEST(jitter, test_dynamic_le) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_dynamic_le.lua", {.debug_mode = debug_mode});
        bool ret_b = false;
        Call(s, type, "test_dynamic_le", ret_b, 5, 6);
        ASSERT_TRUE(ret_b);
    });
}

TEST(jitter, test_more_coverage) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_more_coverage.lua", {.debug_mode = debug_mode});
        double ret = 0.0;
        Call(s, type, "test_more_coverage", ret, 5, 5.0);
        ASSERT_DOUBLE_EQ(ret, 41.0);
    });
}

TEST(jitter, test_shadow_coverage) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_shadow_coverage.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_shadow_coverage", ret, 5);
        ASSERT_EQ(ret, 6);
    });
}

TEST(jitter, test_table_spec) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_table_spec.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_table_spec", ret, 5);
        ASSERT_EQ(ret, 2);
    });
}

TEST(jitter, test_for_no_step) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_for_no_step.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_for_no_step", ret, 5);
        ASSERT_EQ(ret, 15);
    });
}

TEST(jitter, test_complete) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_complete.lua", {.debug_mode = debug_mode, .record_c_code = true});
        double ret_d = 0.0;
        Call(s, type, "test_complete", ret_d, 5, 5.0);
        ASSERT_DOUBLE_EQ(ret_d, 120.0);
    });
}

TEST(jitter, test_specs_helper) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_specs_helper.lua", {.debug_mode = debug_mode});
        double ret_d2 = 0.0;
        Call(s, type, "test_specs_helper", ret_d2, 5);
        ASSERT_DOUBLE_EQ(ret_d2, 112.0);
    });
}

TEST(jitter, test_native_binop) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_native_binop.lua", {.debug_mode = debug_mode});
        double ret_d = 0.0;
        Call(s, type, "test_entry", ret_d, 10, 3, 10.0, 3.0);
        ASSERT_DOUBLE_EQ(ret_d, 2.0);
    });
}

// --- Focused individual test cases (one scenario per test) ---

TEST(jitter, table_constructor_string_int_generic_keys) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_table_constructor_string_int_generic_keys.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, "a", 2, true);
        ASSERT_EQ(ret, 6);
    });
}

TEST(jitter, math_spec_dynamic_call_fallback) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_math_spec_dynamic_call_fallback.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, -5);
        ASSERT_EQ(ret, 6);
    });
}

TEST(jitter, math_spec_string_arg_call) {
    // Verifies that calling a math-specialized function with a string literal arg compiles correctly.
    // The function itself would fail at runtime (arithmetic on string), so we only verify compilation.
    JitterRunHelper([](State *s, JITType type, bool debug_mode) { CompileFile(s, "./jit/test_math_spec_string_arg_call.lua", {.debug_mode = debug_mode}); });
}

TEST(jitter, bitwise_and_on_float_param) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_bitwise_and_on_float_param.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test", ret, 5.0);
        ASSERT_EQ(ret, 1);
    });
}

TEST(jitter, bitnot_on_float_param) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_bitnot_on_float_param.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test", ret, 5.0);
        ASSERT_EQ(ret, ~5LL);
    });
}

TEST(jitter, dynamic_le_comparison) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_dynamic_le_comparison.lua", {.debug_mode = debug_mode});
        bool ret = false;
        Call(s, type, "test", ret, 5, 6);
        ASSERT_TRUE(ret);
        Call(s, type, "test", ret, 6, 5);
        ASSERT_FALSE(ret);
    });
}

TEST(jitter, table_field_access_in_arith) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_table_field_access_in_arith.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5);
        ASSERT_EQ(ret, 6);
    });
}

TEST(jitter, global_const_int_in_expr) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_global_const_int_in_expr.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 3);
        ASSERT_EQ(ret, 45);
    });
}

// 合法的数字写法不能被 malformed number 规则误伤：等长时 flex 取靠前的 {number} 规则。
TEST(jitter, valid_number_forms) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileString(s,
                      ReadLuaSource("./jit/test_valid_number_forms.lua"),
                      {.debug_mode = debug_mode});
        double ret = 0;
        Call(s, type, "test_nums", ret);
        ASSERT_NEAR(ret, 0x1f + 100.0 + 8 + 2, 1e-9);
    });
}

// 长注释的三种收尾都要能用：Lua 风格的 ]]、同层级的 ]==]，以及传统的 --]]。
TEST(jitter, long_comment_forms) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileString(s,
                      ReadLuaSource("./jit/test_long_comment_forms.lua"),
                      {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test_comments", ret);
        ASSERT_EQ(ret, 7);
    });
}

// CRLF 行尾的源码里，\r 出现在字符串之外时应当被跳过而不是报错；
// 只有短字符串内部的裸 \r 才非法（见 exception.raw_newline_in_short_string）。
// 行注释也必须在 \r 处结束，否则 \r 后面的真实代码会被当成注释吞掉。
TEST(jitter, crlf_line_endings) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        std::string crlf_src = ReadLuaSource("./jit/test_crlf_line_endings.lua");
        for (size_t pos = 0; (pos = crlf_src.find('\n', pos)) != std::string::npos; pos += 2) {
            crlf_src.insert(pos, "\r");
        }
        CompileString(s, crlf_src, {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test_crlf", ret);
        ASSERT_EQ(ret, 2);

        // 注释在 \r 处结束，所以 \r 之后的 return 3 是真正的语句
        std::string cr_comment_src = ReadLuaSource("./jit/test_cr_ends_line_comment.lua");
        cr_comment_src.replace(cr_comment_src.find("__CR__"), 6, "\r");
        CompileString(s, cr_comment_src, {.debug_mode = debug_mode});
        Call(s, type, "test_cr_ends_comment", ret);
        ASSERT_EQ(ret, 3);
    });
}

// return 处在块尾的合法形态（含结尾分号、do...end 内的 return）不应被误拒。
TEST(jitter, return_last_forms) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_return_last_forms.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test_return_last_forms", ret);
        ASSERT_EQ(ret, 6);
    });
}

// 文件级只写声明（含空语句）是合法形态，应能正常编译并运行。
TEST(jitter, file_level_decls_only) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_file_level_decls_only.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test_file_level_decls_only", ret);
        ASSERT_EQ(ret, 18);
    });
}

TEST(jitter, bitnot_on_specialized_int) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_bitnot_on_specialized_int.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5);
        ASSERT_EQ(ret, ~5);
    });
}

TEST(jitter, bitnot_on_specialized_float) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_bitnot_on_specialized_float.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5.0);
        ASSERT_EQ(ret, ~5);
    });
}

TEST(jitter, shadow_local_in_do_block) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_shadow_local_in_do_block.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 99);
        ASSERT_EQ(ret, 6);
    });
}

TEST(jitter, table_dynamic_key_constructor) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_table_dynamic_key_constructor.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 7);
        ASSERT_EQ(ret, 2);
    });
}

TEST(jitter, for_loop_no_explicit_step) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_for_loop_no_explicit_step.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5);
        ASSERT_EQ(ret, 15);
    });
}

TEST(jitter, spec_call_with_mixed_type_args) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_spec_call_with_mixed_type_args.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5);
        ASSERT_EQ(ret, 11);
    });
}

TEST(jitter, spec_call_non_math_return) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_spec_call_non_math_return.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5);
        ASSERT_EQ(ret, 10);
    });
}

TEST(jitter, spec_call_dynamic_return) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_spec_call_dynamic_return.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5);
        ASSERT_EQ(ret, 10);
    });
}

TEST(jitter, spec_call_dynamic_arg) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_spec_call_dynamic_arg.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5);
        ASSERT_EQ(ret, 10);
    });
}

TEST(jitter, bitwise_expr_as_cvar) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_bitwise_expr_as_cvar.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5);
        ASSERT_EQ(ret, 5 & 1);
    });
}

TEST(jitter, upvalue_in_specialized_func) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_upvalue_in_specialized_func.lua", {.debug_mode = debug_mode});
        double ret = 0.0;
        Call(s, type, "test", ret, 5.0);
        ASSERT_DOUBLE_EQ(ret, 36.0);
    });
}

TEST(jitter, bool_return_from_spec_func) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_bool_return_from_spec_func.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5);
        ASSERT_EQ(ret, 1);
        Call(s, type, "test", ret, -1);
        ASSERT_EQ(ret, 0);
    });
}

TEST(jitter, spec_func_returning_int) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_spec_func_returning_int.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5);
        ASSERT_EQ(ret, 11);
    });
}

TEST(jitter, spec_func_returning_float) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_spec_func_returning_float.lua", {.debug_mode = debug_mode});
        double ret = 0.0;
        Call(s, type, "test", ret, 5.0);
        ASSERT_DOUBLE_EQ(ret, 11.0);
    });
}

TEST(jitter, set_table_generic_fallback) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_set_table_generic_fallback.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, "mykey", 42);
        ASSERT_EQ(ret, 42);
    });
}

TEST(jitter, fallback_assign_to_spec_var) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_fallback_assign_to_spec_var.lua", {.debug_mode = debug_mode});
        double ret = 0.0;
        Call(s, type, "test", ret, 5, 5.0);
        ASSERT_DOUBLE_EQ(ret, 30.0);
    });
}

TEST(jitter, arith_ops_in_spec_func) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_arith_ops_in_spec_func.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 3, 3.0);
        ASSERT_EQ(ret, 2);
    });
}

TEST(jitter, global_const_int_assign_to_local) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_global_const_int_assign_to_local.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5);
        ASSERT_EQ(ret, 100);
    });
}

TEST(jitter, dynamic_for_loop_bounds) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_dynamic_for_loop_bounds.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 0);
        ASSERT_EQ(ret, 15);
    });
}

TEST(jitter, bool_expr_parens_and_not) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_bool_expr_parens_and_not.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5);
        ASSERT_EQ(ret, 1);
        Call(s, type, "test", ret, -1);
        ASSERT_EQ(ret, 10);
    });
}

TEST(jitter, dynamic_le_with_spec_float) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_dynamic_le_with_spec_float.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5.0);
        ASSERT_EQ(ret, 1);
    });
}

TEST(jitter, bitnot_on_dynamic_expr) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_bitnot_on_dynamic_expr.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test", ret, 5);
        ASSERT_EQ(ret, ~5);
    });
}

TEST(jitter, test_shadow_typed_local) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_shadow_typed_local.lua", {.debug_mode = debug_mode});
        double ret = 0.0;
        Call(s, type, "test_shadow", ret, 1.0);
        EXPECT_DOUBLE_EQ(ret, 1.0);
    });
}

TEST(jitter, test_same_name_var_scope) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_same_name_var_scope.lua", {.debug_mode = debug_mode});
        double ret = 0.0;
        Call(s, type, "test_same_name_var_scope", ret);
        EXPECT_DOUBLE_EQ(ret, 30.0);
    });
}

TEST(jitter, test_math_spec_float_global) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_math_spec_float_global.lua", {.debug_mode = debug_mode});
        double ret = 0.0;
        Call(s, type, "test_global", ret, 1.0);
        EXPECT_DOUBLE_EQ(ret, 2.5);
    });
}

TEST(jitter, test_math_spec_non_spec_call) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_math_spec_non_spec_call.lua", {.debug_mode = debug_mode});
        double ret = 0.0;
        Call(s, type, "test_call", ret, 1.0);
        EXPECT_DOUBLE_EQ(ret, 3.0);
        double ret2 = 0.0;
        Call(s, type, "test_call_non_native", ret2, 1.0);
        EXPECT_DOUBLE_EQ(ret2, 3.0);
    });
}

TEST(jitter, test_math_spec_non_bool_cond) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_math_spec_non_bool_cond.lua", {.debug_mode = debug_mode});
        double ret = 0.0;
        Call(s, type, "test_cond", ret, 1.0);
        EXPECT_DOUBLE_EQ(ret, 2.0);
    });
}

TEST(jitter, test_math_spec_unsupported_op) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_math_spec_unsupported_op.lua", {.debug_mode = debug_mode});
        double ret = 0.0;
        Call(s, type, "test_unsupported", ret, 1.0, 2.0, 3.0);
        EXPECT_DOUBLE_EQ(ret, 1.0);
    });
}

TEST(jitter, test_table_construct_unsupported_key) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_table_construct_unsupported_key.lua", {.debug_mode = debug_mode});
        double ret = 0.0;
        Call(s, type, "test_construct", ret, "abc");
        EXPECT_DOUBLE_EQ(ret, 42.0);
    });
}

TEST(jitter, test_math_spec_non_native_arg) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_math_spec_non_native_arg.lua", {.debug_mode = debug_mode});
        double ret = 0.0;
        Call(s, type, "test_sin", ret, 1.0, "abc");
        EXPECT_DOUBLE_EQ(ret, 4.0);
    });
}

TEST(jitter, test_math_spec_unsupported_unop) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_math_spec_unsupported_unop.lua", {.debug_mode = debug_mode});
        double ret = 0.0;
        Call(s, type, "test_unsupported_unop", ret, 1.0);
        EXPECT_DOUBLE_EQ(ret, 1.0);
    });
}

TEST(jitter, test_math_spec_args_not_list) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_math_spec_args_not_list.lua", {.debug_mode = debug_mode});
        double ret = 0.0;
        Call(s, type, "test_args_not_list", ret, 1.0);
        EXPECT_DOUBLE_EQ(ret, 1.0);
    });
}

TEST(jitter, test_math_call_non_spec_unsupported_arg) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_math_call_non_spec_unsupported_arg.lua", {.debug_mode = debug_mode});
        double ret = 0.0;
        Call(s, type, "test_non_spec_unsupported", ret, "abc");
        EXPECT_DOUBLE_EQ(ret, 3.0);
    });
}

// ============================================================================
// Lua 5.4 comprehensive compatibility tests
// Inspired by lua-5.4.7-tests/ patterns, adapted for FakeLua subset
// ============================================================================

TEST(jitter, test_operators) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_operators.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_precedence", ret);
        EXPECT_EQ(ret, 1);
        Call(s, type, "test_logical", ret);
        EXPECT_EQ(ret, 1);
        Call(s, type, "test_string_concat", ret);
        EXPECT_EQ(ret, 1);
        Call(s, type, "test_complex_expr", ret);
        EXPECT_EQ(ret, 1);
        Call(s, type, "test_numeric_edge", ret);
        EXPECT_EQ(ret, 1);
        Call(s, type, "test_bitwise", ret);
        EXPECT_EQ(ret, 1);
    });
}

TEST(jitter, test_control_flow) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_control_flow.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_nested_for", ret);
        EXPECT_EQ(ret, 1);
        Call(s, type, "test_repeat_break", ret);
        EXPECT_EQ(ret, 1);
        Call(s, type, "test_while_complex", ret);
        EXPECT_EQ(ret, 1);
        Call(s, type, "test_if_elseif_chain", ret);
        EXPECT_EQ(ret, 1);
        Call(s, type, "test_break_nested", ret);
        EXPECT_EQ(ret, 1);
        Call(s, type, "test_repeat_complex", ret);
        EXPECT_EQ(ret, 1);
        Call(s, type, "test_for_step", ret);
        EXPECT_EQ(ret, 1);
        Call(s, type, "test_for_break", ret);
        EXPECT_EQ(ret, 1);
        Call(s, type, "test_deep_if", ret);
        EXPECT_EQ(ret, 1);
    });
}

TEST(jitter, test_functions) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_functions.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_tail_recursion", ret);
        EXPECT_EQ(ret, 1);
        Call(s, type, "test_local_function", ret);
        EXPECT_EQ(ret, 1);
        Call(s, type, "test_multi_params", ret);
        EXPECT_EQ(ret, 1);
        Call(s, type, "test_fibonacci", ret);
        EXPECT_EQ(ret, 1);
        Call(s, type, "test_gcd_func", ret);
        EXPECT_EQ(ret, 1);
        Call(s, type, "test_multi_return_via_table", ret);
        EXPECT_EQ(ret, 1);
        Call(s, type, "test_recursive_power", ret);
        EXPECT_EQ(ret, 1);
    });
}

TEST(jitter, test_tables) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_tables.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_table_basic", ret);
        EXPECT_EQ(ret, 1);
        Call(s, type, "test_table_string_keys", ret);
        EXPECT_EQ(ret, 1);
        Call(s, type, "test_table_buildup", ret);
        EXPECT_EQ(ret, 1);
        Call(s, type, "test_table_mixed", ret);
        EXPECT_EQ(ret, 1);
        Call(s, type, "test_table_length", ret);
        EXPECT_EQ(ret, 1);
        Call(s, type, "test_table_sort", ret);
        EXPECT_EQ(ret, 1);
        Call(s, type, "test_table_matrix", ret);
        EXPECT_EQ(ret, 1);
        Call(s, type, "test_table_sieve", ret);
        EXPECT_EQ(ret, 1);
        Call(s, type, "test_table_fib", ret);
        EXPECT_EQ(ret, 1);
        Call(s, type, "test_table_concat", ret);
        EXPECT_EQ(ret, 1);
        Call(s, type, "test_table_nested", ret);
        EXPECT_EQ(ret, 1);
    });
}

TEST(jitter, test_edge_cases) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_edge_cases.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_mixed_arithmetic", ret);
        EXPECT_EQ(ret, 1);
        Call(s, type, "test_integer_wrap", ret);
        EXPECT_EQ(ret, 1);
        Call(s, type, "test_chained_comparison", ret);
        EXPECT_EQ(ret, 1);
        Call(s, type, "test_complex_logical", ret);
        EXPECT_EQ(ret, 1);
        Call(s, type, "test_local_scope", ret);
        EXPECT_EQ(ret, 1);
        Call(s, type, "test_for_edge", ret);
        EXPECT_EQ(ret, 1);
        Call(s, type, "test_string_basic", ret);
        EXPECT_EQ(ret, 1);
        Call(s, type, "test_ternary_pattern", ret);
        EXPECT_EQ(ret, 1);
        Call(s, type, "test_destructuring", ret);
        EXPECT_EQ(ret, 1);
        Call(s, type, "test_operator_stress", ret);
        EXPECT_EQ(ret, 1);
        Call(s, type, "test_sum_digits_func", ret);
        EXPECT_EQ(ret, 1);
        Call(s, type, "test_reverse_number_func", ret);
        EXPECT_EQ(ret, 1);
    });
}

TEST(jitter, test_32params) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_32params.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_32params", ret, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1);
        ASSERT_EQ(ret, 32);
    });
}

// ===========================================================================
// C++ 直接调用变参 Lua 函数的测试
//
// 约定：
//   - vararg 参数直接传递，Call() 自动打包
//   - 多返回值用 std::tie 自动解包
//   - 调用使用 Call 而非 FakeluaCallByName
// ===========================================================================

// 场景1：纯变参求和——空变参返回 0
TEST(jitter, vararg_from_cpp_sum_no_args) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_vararg_sum.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "sum", ret);
        ASSERT_EQ(ret, 0);
    });
}

TEST(jitter, vararg_from_cpp_sum_one_arg) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_vararg_sum.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "sum", ret, 42LL);
        ASSERT_EQ(ret, 42);
    });
}

TEST(jitter, vararg_from_cpp_sum_multi_args) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_vararg_sum.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "sum", ret, 10LL, 20LL, 30LL);
        ASSERT_EQ(ret, 60);
    });
}

TEST(jitter, vararg_from_cpp_prefix_and_vararg) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_vararg_prefix_and_vararg.lua", {.debug_mode = debug_mode});
        int64_t a = 0, b = 0, c = 0;
        Call(s, type, "prefix_and_vararg", std::tie(a, b, c), 1LL, 2LL, 3LL);
        ASSERT_EQ(a, 1);
        ASSERT_EQ(b, 2);
        ASSERT_EQ(c, 3);
    });
}

TEST(jitter, vararg_from_cpp_prefix_only) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_vararg_prefix_and_vararg.lua", {.debug_mode = debug_mode});
        int64_t a = 0;
        Call(s, type, "prefix_and_vararg", std::tie(a), 99LL);
        ASSERT_EQ(a, 99);
    });
}

TEST(jitter, vararg_from_cpp_or_default_empty) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_vararg_or_default.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "vararg_or_default", ret);
        ASSERT_EQ(ret, -1);
    });
}

TEST(jitter, vararg_from_cpp_or_default_with_arg) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_vararg_or_default.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "vararg_or_default", ret, 7LL);
        ASSERT_EQ(ret, 7);
    });
}

TEST(jitter, test_const_complex_expr) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_const_complex_expr.lua", {.debug_mode = debug_mode});
        CVar ret;
        Call(s, type, "test", ret);

        ASSERT_EQ(ret.type_, static_cast<int>(VarType::Multi));
        VarMulti *m = ret.data_.m;
        ASSERT_EQ(m->GetCount(), 4);

        // a = 30
        ASSERT_EQ(m->GetVars()[0].type_, static_cast<int>(VarType::Int));
        ASSERT_EQ(m->GetVars()[0].data_.i, 30);

        // b = -30
        ASSERT_EQ(m->GetVars()[1].type_, static_cast<int>(VarType::Int));
        ASSERT_EQ(m->GetVars()[1].data_.i, -30);

        // c = -20
        ASSERT_EQ(m->GetVars()[2].type_, static_cast<int>(VarType::Int));
        ASSERT_EQ(m->GetVars()[2].data_.i, -20);

        // d = { val = -20 }
        auto t = TableToVi(s, m->GetVars()[3]);
        ASSERT_EQ(t->ViGetTableSize(), 1);
        ASSERT_EQ(ViTableGetInt(t, "val"), -20);
    });
}

// ============================================================================
// goto/label 合法场景
// ============================================================================

TEST(jitter, goto_forward_skip) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_goto_forward_skip.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_goto_forward_skip", ret);
        ASSERT_EQ(ret, 100);
    });
}

TEST(jitter, goto_backward_loop) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_goto_backward_loop.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_goto_backward_loop", ret);
        ASSERT_EQ(ret, 5);
    });
}

TEST(jitter, goto_label_only) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_goto_label_only.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_label_no_goto", ret);
        ASSERT_EQ(ret, 42);
    });
}

TEST(jitter, goto_continue_simulation) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_goto_continue.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_goto_continue", ret);
        // 奇数之和 1+3+5+7+9 = 25
        ASSERT_EQ(ret, 25);
    });
}

TEST(jitter, native_continue) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_native_continue.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_native_continue", ret);
        // 奇数之和 1+3+5+7+9 = 25
        ASSERT_EQ(ret, 25);
    });
}

TEST(jitter, goto_break_out_of_nested_loops) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_goto_break_out.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_goto_break_out", ret);
        ASSERT_EQ(ret, 21);
    });
}

TEST(jitter, goto_in_if_else) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_goto_in_if_else.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_goto_in_if_else", ret);
        ASSERT_EQ(ret, 0);
    });
}

TEST(jitter, goto_sibling_labels) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_goto_sibling_labels.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_goto_sibling_labels", ret);
        ASSERT_EQ(ret, 1);
    });
}

TEST(jitter, test_table_negative_int_key) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_table_negative_int_key.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_negative_int_key", ret);
        ASSERT_EQ(ret, 1);
        Call(s, type, "test_negative_int_key_write", ret);
        ASSERT_EQ(ret, 1);
        Call(s, type, "test_negative_int_key_mixed", ret);
        ASSERT_EQ(ret, 1);
    });
}

TEST(jitter, c_keyword_func) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_c_keyword_func.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_c_keyword_func", ret);
        ASSERT_EQ(ret, 8);
    });
}

TEST(jitter, c_ident_collision) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_c_ident_collision.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_c_func_name_collision", ret);
        ASSERT_EQ(ret, 3);
        Call(s, type, "test_c_global_vs_func_collision", ret);
        ASSERT_EQ(ret, 107);
    });
}

TEST(jitter, spec_field_collide) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_spec_field_collide.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_spec_field_collide", ret);
        ASSERT_EQ(ret, 1);
    });
}

TEST(jitter, captured_typed_add) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_captured_typed_add.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_captured_typed_add", ret);
        ASSERT_EQ(ret, 11);
        Call(s, type, "test_captured_mutate", ret);
        ASSERT_EQ(ret, 11);
    });
}

TEST(jitter, nested_vararg) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_nested_vararg.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_nested_vararg", ret);
        ASSERT_EQ(ret, 1);
    });
}

TEST(jitter, nan_for_limit) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_nan_for_limit.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_nan_for_limit", ret);
        ASSERT_EQ(ret, 3);
    });
}

TEST(jitter, unm_mininteger) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_unm_mininteger.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_unm_mininteger", ret);
        ASSERT_EQ(ret, 1);
    });
}

TEST(jitter, spec_c_keyword) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_spec_c_keyword.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_spec_c_keyword", ret);
        ASSERT_EQ(ret, 7);
    });
}

TEST(jitter, nan_float_for) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_nan_float_for.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_nan_float_for", ret);
        ASSERT_EQ(ret, 1);
        Call(s, type, "test_nan_float_for_neg", ret);
        ASSERT_EQ(ret, 1);
        Call(s, type, "test_nan_dynamic_float", ret, 0.0 / 0.0);
        ASSERT_EQ(ret, 1);
        Call(s, type, "test_nan_dynamic_int_neg", ret, 0.0 / 0.0);
        ASSERT_EQ(ret, 3);
        Call(s, type, "test_nan_dynamic_int_pos", ret, 0.0 / 0.0);
        ASSERT_EQ(ret, 0);
    });
}

TEST(jitter, spec_field_merge_sanitize) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_spec_field_merge_sanitize.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_spec_field_merge_sanitize", ret, true);
        ASSERT_EQ(ret, 1);
        Call(s, type, "test_spec_field_merge_sanitize", ret, false);
        ASSERT_EQ(ret, 2);
    });
}

TEST(jitter, tail_call) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_tail_call.lua", {.debug_mode = debug_mode});
        int64_t ret = 0;
        Call(s, type, "test_tail_sum", ret);
        ASSERT_EQ(ret, 1);
        Call(s, type, "test_tail_even_odd", ret);
        ASSERT_EQ(ret, 1);
        Call(s, type, "test_tail_other_func", ret);
        ASSERT_EQ(ret, 1);
        Call(s, type, "test_tail_multi_ret", ret);
        ASSERT_EQ(ret, 1);
        Call(s, type, "test_tail_arity", ret);
        ASSERT_EQ(ret, 1);
        Call(s, type, "test_tail_vararg", ret);
        ASSERT_EQ(ret, 1);
        Call(s, type, "test_tail_closure", ret);
        ASSERT_EQ(ret, 1);
    });
}

TEST(jitter, test_binop_no_space) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_binop_no_space.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test_sub_no_space", ret);
        ASSERT_EQ(ret, 1);
        Call(s, type, "test_unary_minus_still_works", ret);
        ASSERT_EQ(ret, 1);
    });
}

TEST(jitter, test_for_in_factory) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_for_in_factory.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test_for_in_factory", ret);
        ASSERT_EQ(ret, 1);
        Call(s, type, "test_for_in_mypairs", ret);
        ASSERT_EQ(ret, 1);
        Call(s, type, "test_for_in_two_returns", ret);
        ASSERT_EQ(ret, 1);
    });
}

TEST(jitter, test_method_eval_order) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_method_eval_order.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test_method_eval_order", ret);
        ASSERT_EQ(ret, 1);
    });
}

TEST(jitter, test_table_float_key_precise) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_table_float_key_precise.lua", {.debug_mode = debug_mode});
        int ret = 0;
        Call(s, type, "test_float_key_precise", ret);
        ASSERT_EQ(ret, 1);
    });
}

TEST(jitter, precise_mixed_numeric_compare) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_numeric_eval_once.lua", {.debug_mode = debug_mode});
        int64_t ret = -1;
        Call(s, type, "test_precise_mixed_compare", ret);
        ASSERT_EQ(ret, 0);
    });
}

TEST(jitter, numeric_eval_once) {
    JitterRunHelper([](State *s, JITType type, bool debug_mode) {
        CompileFile(s, "./jit/test_numeric_eval_once.lua", {.debug_mode = debug_mode});
        int64_t ret = -1;
        Call(s, type, "test_and_or_eval_once", ret);
        ASSERT_EQ(ret, 2);
        ret = -1;
        Call(s, type, "test_math_inline_eval_once", ret);
        ASSERT_EQ(ret, 5);
        ret = -1;
        Call(s, type, "test_numeric_ternary_once", ret, 1);
        ASSERT_EQ(ret, 1);
        ret = -1;
        Call(s, type, "test_numeric_ternary_once", ret, -1);
        ASSERT_EQ(ret, 1);
    });
}

namespace {
void SetTestEnv(const char *name, const char *value) {
#if defined(_WIN32)
    // MinGW/MSVC: empty value clears getenv for gcc_jit's FAKELUA_CC check.
    const std::string entry = std::string(name) + "=" + (value ? value : "");
    _putenv(entry.c_str());
#else
    if (value) {
        setenv(name, value, 1);
    } else {
        unsetenv(name);
    }
#endif
}
}// namespace

TEST(jitter, gcc_jit_env_and_paths) {
    StateConfig cfg;
    cfg.gcc_config.include_paths.push_back("/usr/include");
    cfg.gcc_config.library_paths.push_back("/usr/lib");
    cfg.gcc_config.libraries.push_back("m");
    State *s = FakeluaNewState(cfg);
    ASSERT_NE(s, nullptr);

    SetTestEnv("FAKELUA_CC", "gcc");
    CompileConfig ccfg;
    ccfg.debug_mode = true;
    EXPECT_NO_THROW(CompileString(s, ReadLuaSource("./jit/test_gcc_libraries_config_success.lua"), ccfg));
    double res = 0;
    Call(s, JIT_GCC, "gcc_cov_fn", res);
    EXPECT_EQ(res, 1.0);

    // Force GCC failure to hit JoinCommand / CleanupOnError / log-read paths.
    // Use a nonexistent binary so Windows/MinGW and POSIX both fail the spawn.
    SetTestEnv("FAKELUA_CC", "fakelua_nonexistent_cc_for_cov");
    EXPECT_THROW(CompileString(s, ReadLuaSource("./jit/test_gcc_missing_compiler_failure.lua"), ccfg), std::exception);
    SetTestEnv("FAKELUA_CC", nullptr);
    FakeluaDeleteState(s);
}

TEST(jitter, tcc_libraries_config_path) {
    StateConfig cfg;
    // Exercise tcc_add_library loop; missing lib still reaches that line before compile fails.
    cfg.tcc_config.libraries.push_back("fakelua_missing_lib_for_cov");
    State *s = FakeluaNewState(cfg);
    ASSERT_NE(s, nullptr);
    CompileConfig ccfg;
    ccfg.debug_mode = true;
    EXPECT_THROW(CompileString(s, ReadLuaSource("./jit/test_tcc_missing_library_failure.lua"), ccfg), std::exception);
    FakeluaDeleteState(s);
}

namespace {
// MinGW libstdc++ remove_all can livelock in recursive_directory_iterator::__erase
// when a child is open or delete-pending and fs::remove returns failure without an
// error_code (while (!ec) retries the same entry). External cleanup in these tests
// therefore uses a one-pass, share-delete/POSIX unlink that never retries.
void RemoveTreeBestEffort(const std::filesystem::path &path) {
#if defined(_WIN32)
    WIN32_FILE_ATTRIBUTE_DATA attrs{};
    if (!GetFileAttributesExW(path.wstring().c_str(), GetFileExInfoStandard, &attrs)) return;
    if (attrs.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
        WIN32_FIND_DATAW data{};
        HANDLE find = FindFirstFileW((path / "*").wstring().c_str(), &data);
        if (find != INVALID_HANDLE_VALUE) {
            do {
                if (data.cFileName[0] == L'.' && (data.cFileName[1] == L'\0' || (data.cFileName[1] == L'.' && data.cFileName[2] == L'\0'))) continue;
                RemoveTreeBestEffort(path / data.cFileName);
            } while (FindNextFileW(find, &data));
            FindClose(find);
        }
    }
    HANDLE handle = CreateFileW(path.wstring().c_str(), DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return;

    struct DispositionEx {
        DWORD Flags;
    } posix{0x00000001 | 0x00000002};// FILE_DISPOSITION_FLAG_DELETE | POSIX_SEMANTICS

    if (!SetFileInformationByHandle(handle, static_cast<FILE_INFO_BY_HANDLE_CLASS>(21), &posix, sizeof(posix))) {
        FILE_DISPOSITION_INFO info{};
        info.DeleteFile = TRUE;
        SetFileInformationByHandle(handle, FileDispositionInfo, &info, sizeof(info));
    }
    CloseHandle(handle);
#else
    std::error_code ec;
    std::filesystem::remove_all(path, ec);
#endif
}

struct JitCacheTestDir {
    std::filesystem::path path = GenerateTmpFilename("jit_cache_test_", ".dir");

    JitCacheTestDir() {
        std::filesystem::create_directory(path);
        std::filesystem::permissions(path, std::filesystem::perms::owner_all);
    }

    ~JitCacheTestDir() {
        RemoveTreeBestEffort(path);
    }

    StateConfig Config() const {
        StateConfig cfg;
        cfg.log_level = LogLevel::Off;
        cfg.gcc_config.cache_directory = path.string();
        return cfg;
    }

    std::vector<std::filesystem::path> Entries() const {
        std::vector<std::filesystem::path> entries;
        for (const auto &entry: std::filesystem::directory_iterator(path))
            if (entry.is_directory() && std::filesystem::exists(entry.path() / "image")) entries.push_back(entry.path());
        return entries;
    }
};

CompileConfig CacheCompileConfig() {
    CompileConfig cfg;
    cfg.debug_mode = false;
    DisableAllJit(cfg);
    cfg.disable_jit[JIT_GCC] = false;
    return cfg;
}

const std::string kCacheSource = ReadLuaSource("./jit/test_jit_gcc_cache_shared_source.lua");

void CheckCacheState(State *s) {
    int64_t n = 0;
    Call(s, JIT_GCC, "cache_value", n, 4);
    EXPECT_EQ(n, 21);
    Call(s, JIT_GCC, "cache_run", n, 9);
    EXPECT_EQ(n, 12);
    std::string text;
    Call(s, JIT_GCC, "cache_string", text);
    EXPECT_EQ(text, std::string("a\0\xff\"\\\n中文", 12));
    Call(s, JIT_GCC, "cache_lookup", text, std::string("name"));
    EXPECT_EQ(text, "shared");
}
}// namespace
#if defined(FAKELUA_TEST_NO_GCC_CACHE)
TEST(jitter, gcc_cache_coverage_bypass) {
    JitCacheTestDir dir;
    FakeluaStateGuard s(dir.Config());
    CompileString(s.GetState(), kCacheSource, CacheCompileConfig());
    CheckCacheState(s.GetState());
    EXPECT_TRUE(dir.Entries().empty());
}
#endif
namespace {
struct CacheTestEnvironment {
    struct Value {
        std::string name, value;
        bool present;
    };

    std::vector<Value> values;

    void Set(const char *name, const std::string &value) {
        const char *old = std::getenv(name);
        values.push_back({name, old ? old : "", old != nullptr});
        SetTestEnv(name, value.c_str());
    }

    ~CacheTestEnvironment() {
        for (auto it = values.rbegin(); it != values.rend(); ++it) SetTestEnv(it->name.c_str(), it->present ? it->value.c_str() : nullptr);
    }
};

struct CacheArtifactFixture {
    JitCacheTestDir dir;
    std::string source = (dir.path / "input.c").string();
    std::string binary = (dir.path / "output.so").string();
    std::string deps = (dir.path / "input.d").string();
    std::string restored = (dir.path / "restored.so").string();
#if defined(__APPLE__)
    const char *compiler = "clang";
#else
    const char *compiler = "gcc";
#endif
    CacheArtifactFixture() {
        std::ofstream(source) << "source";
        std::ofstream(binary) << "test artifact bytes";
        // Use only the basename; the source itself is excluded from dependencies.
        std::string escaped;
        for (char c: source) {
            if (c == ' ' || c == '#' || c == '\\') escaped += '\\';
            if (c == '$') escaped += '$';
            escaped += c;
        }
        std::ofstream(deps) << "flua: " << escaped << "\n";
    }

    void Publish(const std::string &key, size_t limit) {
        auto cfg = dir.Config().gcc_config;
        cfg.cache_max_entries = limit;
        GccCache cache(cfg, compiler, key, false);
        cache.Publish(binary, deps, source);
    }

    bool Restore(const std::string &key, size_t limit) {
        auto cfg = dir.Config().gcc_config;
        cfg.cache_max_entries = limit;
        GccCache cache(cfg, compiler, key, false);
        return cache.Restore(restored);
    }
};
}// namespace

#if !defined(FAKELUA_TEST_NO_GCC_CACHE)
TEST(jitter, gcc_cache_default_temp_root_and_custom_override) {
    JitCacheTestDir temp;
    CacheTestEnvironment env;
    for (auto name: {"TMPDIR", "TMP", "TEMP"}) env.Set(name, temp.path.string());
    env.Set("XDG_CACHE_HOME", (temp.path / "unused-xdg").string());
    env.Set("LOCALAPPDATA", (temp.path / "unused-localappdata").string());
    auto root = temp.path / "fakelua" / "cache";
#if !defined(_WIN32)
    root /= "uid-" + std::to_string(getuid());
#endif
    EXPECT_EQ(std::filesystem::path(GetTmpDirectory()), temp.path / "fakelua");
    StateConfig config;
    config.log_level = LogLevel::Off;
    {
        FakeluaStateGuard s(config);
        CompileString(s.GetState(), ReadLuaSource("./jit/test_gcc_cache_default_path.lua"), CacheCompileConfig());
        int64_t n = 0;
        Call(s.GetState(), JIT_GCC, "cache_default_path", n);
        EXPECT_EQ(n, 37);
    }
    ASSERT_TRUE(std::filesystem::exists(root));
    size_t entries = 0;
    for (const auto &item: std::filesystem::directory_iterator(root))
        if (item.is_directory() && std::filesystem::exists(item.path() / "image")) ++entries;
    EXPECT_EQ(entries, 1u);
#if !defined(_WIN32)
    EXPECT_EQ(std::filesystem::status(root).permissions() & std::filesystem::perms::all, std::filesystem::perms::owner_all);
#endif
    EXPECT_FALSE(std::filesystem::exists(temp.path / "unused-xdg"));
    EXPECT_FALSE(std::filesystem::exists(temp.path / "unused-localappdata"));
    JitCacheTestDir custom;
    {
        FakeluaStateGuard s(custom.Config());
        CompileString(s.GetState(), ReadLuaSource("./jit/test_gcc_cache_default_path.lua"), CacheCompileConfig());
    }
    EXPECT_EQ(custom.Entries().size(), 1u);
}

#endif

TEST(jitter, gcc_cache_fifo_limit_and_hits_do_not_reorder) {
    CacheArtifactFixture f;
    EXPECT_EQ(StateGCCConfig{}.cache_max_entries, 256u);
    f.Publish("first C", 2);
    f.Publish("second C", 2);
    ASSERT_EQ(f.dir.Entries().size(), 2u);
    EXPECT_TRUE(f.Restore("first C", 2));// FIFO, not LRU
    f.Publish("third C", 2);
    ASSERT_EQ(f.dir.Entries().size(), 2u);
    EXPECT_FALSE(f.Restore("first C", 2));
    EXPECT_TRUE(f.Restore("second C", 2));
    EXPECT_TRUE(f.Restore("third C", 2));
    // Lowering the limit takes effect even on the next lookup, not only writes.
    EXPECT_TRUE(f.Restore("third C", 1));
    EXPECT_EQ(f.dir.Entries().size(), 1u);
    EXPECT_FALSE(f.Restore("second C", 1));
}

TEST(jitter, gcc_cache_zero_unlimited_and_unrelated_files_preserved) {
    CacheArtifactFixture f;
    std::filesystem::create_directory(f.dir.path / "user-data");
    std::ofstream(f.dir.path / "user-data" / "image") << "not a cache entry";
    auto partial = f.dir.path / std::string(64, 'f');
    std::filesystem::create_directory(partial);
    std::ofstream(partial / "image") << "partial";
    for (int i = 0; i < 4; ++i) f.Publish("unlimited " + std::to_string(i), 0);
    EXPECT_EQ(f.dir.Entries().size(), 6u);// includes intentionally unrelated/partial fixtures
    f.Publish("bounded", 1);
    EXPECT_EQ(f.dir.Entries().size(), 3u);
    EXPECT_TRUE(std::filesystem::exists(f.dir.path / "user-data" / "image"));
    EXPECT_TRUE(std::filesystem::exists(partial / "image"));
    EXPECT_TRUE(f.Restore("bounded", 1));
}

TEST(jitter, gcc_cache_corrupt_fifo_metadata_does_not_poison_writes) {
    CacheArtifactFixture f;
    f.Publish("old metadata", 2);
    auto entry = f.dir.Entries().at(0);
    {
        std::ofstream out(entry / "published", std::ios::trunc);
        out << "18446744073709551615";
    }
    f.Publish("after overflow", 2);
    EXPECT_EQ(f.dir.Entries().size(), 2u);
    EXPECT_TRUE(f.Restore("after overflow", 2));
    {
        std::ofstream out(entry / "published", std::ios::trunc);
        out << "damaged";
    }
    f.Publish("after malformed", 2);
    EXPECT_EQ(f.dir.Entries().size(), 2u);
    EXPECT_TRUE(f.Restore("after malformed", 2));
}

#if !defined(FAKELUA_TEST_NO_GCC_CACHE)
TEST(jitter, gcc_cache_eviction_preserves_loaded_modules) {
    JitCacheTestDir dir;
    auto config = dir.Config();
    config.gcc_config.cache_max_entries = 1;
    FakeluaStateGuard live(config);
    CompileString(live.GetState(), kCacheSource, CacheCompileConfig());
    CheckCacheState(live.GetState());
    auto old = dir.Entries().at(0);
    {
        FakeluaStateGuard other(config);
        CompileString(other.GetState(), ReadLuaSource("./jit/test_gcc_cache_other_state_source.lua"), CacheCompileConfig());
        CheckCacheState(live.GetState());
    }
    EXPECT_FALSE(std::filesystem::exists(old));
    EXPECT_EQ(dir.Entries().size(), 1u);
    CheckCacheState(live.GetState());
}

#endif

TEST(jitter, gcc_cache_fifo_concurrent_publishers_and_readers) {
    CacheArtifactFixture f;
    std::atomic<int> ready{0}, failures{0};
    std::vector<std::thread> threads;
    for (int i = 0; i < 8; ++i)
        threads.emplace_back([&, i] {
            ++ready;
            while (ready.load() != 8) std::this_thread::yield();
            try {
                auto cfg = f.dir.Config().gcc_config;
                cfg.cache_max_entries = 2;
                auto key = "parallel C " + std::to_string(i);
                GccCache cache(cfg, f.compiler, key, false);
                cache.Publish(f.binary, f.deps, f.source);
                // Another publisher may evict us before Restore; either outcome is valid.
                if (cache.Restore(f.restored + std::to_string(i))) {
                    std::ifstream in(f.restored + std::to_string(i));
                    std::string bytes;
                    std::getline(in, bytes);
                    if (bytes != "test artifact bytes") ++failures;
                }
            } catch (...) {
                ++failures;
            }
        });
    for (auto &thread: threads) thread.join();
    EXPECT_EQ(failures.load(), 0);
    EXPECT_EQ(f.dir.Entries().size(), 2u);
    size_t locks = 0;
    for (const auto &item: std::filesystem::directory_iterator(f.dir.path))
        if (item.path().extension() == ".lock") ++locks;
    EXPECT_LE(locks, 257u);
}
#if !defined(_WIN32)
TEST(jitter, gcc_cache_fifo_process_publishers) {
    CacheArtifactFixture f;
    std::vector<pid_t> children;
    for (int i = 0; i < 4; ++i) {
        auto pid = fork();
        ASSERT_GE(pid, 0);
        if (!pid) {
            f.Publish("process C " + std::to_string(i), 2);
            _exit(0);
        }
        children.push_back(pid);
    }
    for (auto pid: children) {
        int status = 0;
        ASSERT_EQ(waitpid(pid, &status, 0), pid);
        ASSERT_TRUE(WIFEXITED(status));
        EXPECT_EQ(WEXITSTATUS(status), 0);
    }
    EXPECT_EQ(f.dir.Entries().size(), 2u);
}

TEST(jitter, gcc_cache_unlinked_live_lock_does_not_replace_new_publication) {
    CacheArtifactFixture f;
    auto cfg = f.dir.Config().gcc_config;
    int signal[2];
    ASSERT_EQ(pipe(signal), 0);
    // Fork before acquiring the parent's in-process mutex; the child represents
    // an independently started process with no inherited held synchronization.
    auto child = fork();
    ASSERT_GE(child, 0);
    if (!child) {
        close(signal[1]);
        char mark = 0;
        if (read(signal[0], &mark, 1) != 1) _exit(2);
        close(signal[0]);
        f.Publish("unlinked lock C", 2);
        _exit(0);
    }
    close(signal[0]);
    {
        GccCache original(cfg, f.compiler, "unlinked lock C", false);
        for (const auto &item: std::filesystem::directory_iterator(f.dir.path))
            if (item.path().extension() == ".lock") std::filesystem::remove(item.path());
        const char mark = 'x';
        ASSERT_EQ(write(signal[1], &mark, 1), 1);
        close(signal[1]);
        int status = 0;
        ASSERT_EQ(waitpid(child, &status, 0), child);
        ASSERT_TRUE(WIFEXITED(status));
        ASSERT_EQ(WEXITSTATUS(status), 0);
        ASSERT_EQ(f.dir.Entries().size(), 1u);
        auto image = f.dir.Entries()[0] / "image";
        auto stamp = std::filesystem::last_write_time(image);
        EXPECT_FALSE(original.Restore(f.restored));
        original.Publish(f.binary, f.deps, f.source);
        EXPECT_EQ(std::filesystem::last_write_time(image), stamp);
    }
    EXPECT_TRUE(f.Restore("unlinked lock C", 2));
}

TEST(jitter, gcc_cache_private_root_and_symlink_rejection) {
    CacheArtifactFixture f;
    auto config = f.dir.Config().gcc_config;
    auto shared = f.dir.path / "shared";
    std::filesystem::create_directory(shared);
    std::filesystem::permissions(shared, std::filesystem::perms::all);
    config.cache_directory = (shared / "cache").string();
    {
        GccCache cache(config, f.compiler, "unsafe parent", false);
        cache.Publish(f.binary, f.deps, f.source);
    }
    EXPECT_FALSE(std::filesystem::exists(shared / "cache"));
    auto target = f.dir.path / "target";
    std::filesystem::create_directory(target);
    auto link = f.dir.path / "link";
    std::filesystem::create_directory_symlink(target, link);
    config.cache_directory = link.string();
    {
        GccCache cache(config, f.compiler, "unsafe link", false);
        cache.Publish(f.binary, f.deps, f.source);
    }
    EXPECT_TRUE(std::filesystem::is_empty(target));
}
#endif
TEST(jitter, gcc_cache_external_cleanup_races_restore_without_partial_copy) {
    CacheArtifactFixture f;
    const std::string bytes(8 * 1024 * 1024, 'x');
    {
        std::ofstream out(f.binary, std::ios::binary | std::ios::trunc);
        out << bytes;
    }
    auto cfg = f.dir.Config().gcc_config;
    GccCache cache(cfg, f.compiler, "cleanup racing image read", false);
    for (int i = 0; i < 3; ++i) {
        cache.Publish(f.binary, f.deps, f.source);
        ASSERT_EQ(f.dir.Entries().size(), 1u);
        auto entry = f.dir.Entries()[0];
        std::atomic<bool> started{false};
        std::thread cleaner([&] {
            while (!started.load()) std::this_thread::yield();
            RemoveTreeBestEffort(entry);
        });
        started = true;
        bool restored = cache.Restore(f.restored);
        cleaner.join();
        if (restored) {
            std::ifstream in(f.restored, std::ios::binary);
            std::string actual((std::istreambuf_iterator<char>(in)), {});
            EXPECT_EQ(actual, bytes);
        }
    }
    cache.Publish(f.binary, f.deps, f.source);
    EXPECT_TRUE(cache.Restore(f.restored));
}

TEST(jitter, gcc_cache_removed_entry_and_root_are_recoverable) {
    CacheArtifactFixture f;
    auto cfg = f.dir.Config().gcc_config;
    {
        GccCache cache(cfg, f.compiler, "removed while compiling", false);
        // External cleanup may unlink cache files and, on Windows, share-deleted lock names.
        RemoveTreeBestEffort(f.dir.path);
        EXPECT_FALSE(cache.Restore(f.restored));
        EXPECT_NO_THROW(cache.Publish(f.binary, f.deps, f.source));
    }
    // Restore our compile inputs outside the deleted cache root.
    std::filesystem::create_directories(f.dir.path);
    std::filesystem::permissions(f.dir.path, std::filesystem::perms::owner_all);
    std::ofstream(f.source) << "source";
    std::ofstream(f.binary) << "test artifact bytes";
    std::string escaped;
    for (char c: f.source) {
        if (c == ' ' || c == '#' || c == '\\') escaped += '\\';
        if (c == '$') escaped += '$';
        escaped += c;
    }
    std::ofstream(f.deps) << "flua: " << escaped << "\n";
    f.Publish("recreated root", 2);
    EXPECT_TRUE(f.Restore("recreated root", 2));
    auto entry = f.dir.Entries().at(0);
    std::filesystem::remove_all(entry);
    EXPECT_FALSE(f.Restore("recreated root", 2));
    f.Publish("recreated root", 2);
    EXPECT_TRUE(f.Restore("recreated root", 2));
}

#if !defined(FAKELUA_TEST_NO_GCC_CACHE)
TEST(jitter, gcc_cache_external_cleanup_during_compile_and_live_execution) {
    JitCacheTestDir dir;
    auto config = dir.Config();
    config.gcc_config.cache_max_entries = 2;
    FakeluaStateGuard live(config);
    CompileString(live.GetState(), kCacheSource, CacheCompileConfig());
    std::atomic<bool> stop{false};
    std::thread cleaner([&] {
        while (!stop.load()) {
            RemoveTreeBestEffort(dir.path);
            std::this_thread::yield();
        }
    });
    // Always join even when compilation throws, so failures remain diagnostic.
    try {
        for (int i = 0; i < 2; ++i) {
            FakeluaStateGuard other(config);
            CompileString(other.GetState(), kCacheSource + (i == 0 ? ReadLuaSource("./jit/test_gcc_cache_cleanup_extra_zero.lua") : ReadLuaSource("./jit/test_gcc_cache_cleanup_extra_one.lua")), CacheCompileConfig());
            CheckCacheState(other.GetState());
            CheckCacheState(live.GetState());
        }
    } catch (...) {
        stop = true;
        cleaner.join();
        throw;
    }
    stop = true;
    cleaner.join();
    CheckCacheState(live.GetState());
    {
        FakeluaStateGuard recovered(config);
        CompileString(recovered.GetState(), kCacheSource, CacheCompileConfig());
        CheckCacheState(recovered.GetState());
    }
    EXPECT_EQ(dir.Entries().size(), 1u);
}

TEST(jitter, gcc_cache_states_strings_closures_and_lifetime) {
    JitCacheTestDir dir;
    auto cfg = CacheCompileConfig();
    cfg.record_c_code = true;
    FakeluaStateGuard first(dir.Config());
    CompileString(first.GetState(), kCacheSource, cfg);
    CheckCacheState(first.GetState());
    auto entries = dir.Entries();
    ASSERT_EQ(entries.size(), 1u);
    auto stamp = std::filesystem::last_write_time(entries[0] / "image");
    {
        FakeluaStateGuard second(dir.Config());
        // Perturb its intern table: no address or allocation-order dependencies.
        (void) second.GetState()->GetConstString().Alloc("unrelated interned string");
        CompileString(second.GetState(), kCacheSource, cfg);
        CheckCacheState(second.GetState());
        CheckCacheState(first.GetState());
        EXPECT_EQ(GetLastRecordedCCode(first.GetState()), GetLastRecordedCCode(second.GetState()));
    }
    CheckCacheState(first.GetState());
    CompileString(first.GetState(), kCacheSource, cfg);
    CheckCacheState(first.GetState());
    ASSERT_EQ(dir.Entries().size(), 1u);
    EXPECT_EQ(stamp, std::filesystem::last_write_time(entries[0] / "image"));
}

TEST(jitter, gcc_cache_interned_identity_survives_actual_module_unload) {
    JitCacheTestDir dir;
    auto cfg = CacheCompileConfig();
    FakeluaStateGuard state(dir.Config());
    auto *s = state.GetState();
    const std::string producer = ReadLuaSource("./jit/test_jit_gcc_cache_export_interned_id.lua");
    CompileString(s, producer, cfg);
    const auto image = dir.Entries().at(0) / "image";
    const auto stamp = std::filesystem::last_write_time(image);
    std::weak_ptr<JITHandle> old = s->GetVM().GetFunction("cache_export_id").GetHandle(JIT_GCC);
    CVar value = inter::DispatchCall(s, s->GetVM().FindFunction("cache_export_id")->GetAddr(JIT_GCC), nullptr, 0, JIT_GCC);
    if (value.type_ == static_cast<int>(VarType::Multi)) value = inter::GetMultiCVarElement(value, 0);
    ASSERT_EQ(value.type_, static_cast<int>(VarType::StringId));
    const std::string text("shared\0identity", 15);
    EXPECT_EQ(value.data_.i, s->GetConstString().Alloc(text));
    CompileString(s, ReadLuaSource("./jit/test_jit_gcc_cache_consume_interned_id.lua"),
                  cfg);
    // Replace every producer export (including init): the weak handle proves
    // this really unloads the first image, not merely loads another module.
    CompileString(s, producer, cfg);
    EXPECT_TRUE(old.expired());
    EXPECT_EQ(std::filesystem::last_write_time(image), stamp);
    inter::Reset(s);
    EXPECT_EQ(s->GetConstString().GetString(value.data_.i), text);
    const auto result = inter::DispatchCall(s, s->GetVM().FindFunction("cache_consume_id")->GetAddr(JIT_GCC), &value, 1, JIT_GCC);
    EXPECT_EQ(inter::FakeluaToNative<int64_t>(s, result), 71);
    CVar reloaded = inter::DispatchCall(s, s->GetVM().FindFunction("cache_export_id")->GetAddr(JIT_GCC), nullptr, 0, JIT_GCC);
    if (reloaded.type_ == static_cast<int>(VarType::Multi)) reloaded = inter::GetMultiCVarElement(reloaded, 0);
    EXPECT_EQ(reloaded.type_, static_cast<int>(VarType::StringId));
    EXPECT_EQ(reloaded.data_.i, value.data_.i);
    EXPECT_EQ(dir.Entries().size(), 2u);
}

TEST(jitter, gcc_cache_nonnumeric_initializers_are_per_load_and_per_state) {
    JitCacheTestDir dir;
    auto cfg = CacheCompileConfig();
    const std::string source = ReadLuaSource("./jit/test_jit_gcc_cache_nonnumeric_initializer_table.lua");
    int calls_a = 0, calls_b = 0;
    std::string seed_a = "first", seed_b = "second";
    FakeluaStateGuard first(dir.Config()), second(dir.Config());
    RegisterNativeFunction(first.GetState(), "cache_load_seed", false, std::function<std::string(State *)>([&](State *) {
                               ++calls_a;
                               return seed_a;
                           }));
    RegisterNativeFunction(second.GetState(), "cache_load_seed", false, std::function<std::string(State *)>([&](State *) {
                               ++calls_b;
                               return seed_b;
                           }));
    CompileString(first.GetState(), source, cfg);
    ASSERT_EQ(dir.Entries().size(), 1u);
    const auto image = dir.Entries()[0] / "image";
    const auto stamp = std::filesystem::last_write_time(image);
    CompileString(second.GetState(), source, cfg);
    EXPECT_EQ(calls_a, 1);
    EXPECT_EQ(calls_b, 1);
    std::string result;
    for (int i = 0; i < 3; ++i) {
        Call(first.GetState(), JIT_GCC, "cache_read_seed", result);
        EXPECT_EQ(result, "first");
        Call(second.GetState(), JIT_GCC, "cache_read_seed", result);
        EXPECT_EQ(result, "second");
    }
    EXPECT_EQ(calls_a, 1);
    EXPECT_EQ(calls_b, 1);
    std::weak_ptr<JITHandle> old = first.GetState()->GetVM().GetFunction("cache_read_seed").GetHandle(JIT_GCC);
    seed_a = "reloaded";
    CompileString(first.GetState(), source, cfg);
    EXPECT_TRUE(old.expired());
    EXPECT_EQ(calls_a, 2);
    EXPECT_EQ(calls_b, 1);
    Call(first.GetState(), JIT_GCC, "cache_read_seed", result);
    EXPECT_EQ(result, "reloaded");
    Call(second.GetState(), JIT_GCC, "cache_read_seed", result);
    EXPECT_EQ(result, "second");
    EXPECT_EQ(dir.Entries().size(), 1u);
    EXPECT_EQ(std::filesystem::last_write_time(image), stamp);
}

TEST(jitter, gcc_cache_failed_runtime_init_does_not_cache_state) {
    JitCacheTestDir dir;
    auto cfg = CacheCompileConfig();
    const std::string source = ReadLuaSource("./jit/test_jit_gcc_cache_nonnumeric_initializer_local.lua");
    int calls = 0;
    bool fail = true;
    FakeluaStateGuard good(dir.Config());
    RegisterNativeFunction(good.GetState(), "cache_load_seed", false, std::function<std::string(State *)>([&](State *) {
                               ++calls;
                               if (fail) throw std::runtime_error("expected init failure");
                               return std::string("recovered");
                           }));
    EXPECT_THROW(CompileString(good.GetState(), source, cfg), std::exception);
    // Valid machine code may be published before Lua initialization. Retrying
    // in the SAME State must unload its old image and remove its Lua location,
    // not retain dangling diagnostic pointers or a partially initialized flag.
    ASSERT_EQ(dir.Entries().size(), 1u);
    const auto image = dir.Entries()[0] / "image";
    const auto stamp = std::filesystem::last_write_time(image);
    std::weak_ptr<JITHandle> old = good.GetState()->GetVM().GetFunction("cache_read_seed").GetHandle(JIT_GCC);
    fail = false;
    CompileString(good.GetState(), source, cfg);
    EXPECT_TRUE(old.expired());
    EXPECT_EQ(good.GetState()->GetLuaLocs(JIT_GCC).size(), 1u);
    std::string result;
    Call(good.GetState(), JIT_GCC, "cache_read_seed", result);
    EXPECT_EQ(result, "recovered");
    EXPECT_EQ(calls, 2);
    EXPECT_EQ(std::filesystem::last_write_time(image), stamp);
}

TEST(jitter, gcc_cache_recursive_same_key_init_owns_exact_location) {
    JitCacheTestDir dir;
    auto cfg = CacheCompileConfig();
    FakeluaStateGuard state(dir.Config());
    auto *s = state.GetState();
    const std::string source = ReadLuaSource("./jit/test_jit_gcc_cache_recursive_same_key_init.lua");
    bool entered = false;
    int calls = 0;
    std::weak_ptr<JITHandle> outer;
    RegisterNativeFunction(s, "cache_reenter", false, std::function<int64_t(State *)>([&](State *current) {
                               ++calls;
                               if (!entered) {
                                   entered = true;
                                   outer = current->GetVM().GetFunction("cache_recursive_value").GetHandle(JIT_GCC);
                                   // The same cache key must already be unlocked. The inner image
                                   // replaces all outer exports while its init is still running.
                                   CompileString(current, source, cfg);
                               }
                               return int64_t{0};
                           }));
    CompileString(s, source, cfg);
    EXPECT_EQ(calls, 2);
    EXPECT_TRUE(outer.expired());
    EXPECT_EQ(s->GetLuaLocs(JIT_GCC).size(), 1u);
    int64_t result = 0;
    Call(s, JIT_GCC, "cache_recursive_value", result);
    EXPECT_EQ(result, 11);
    EXPECT_EQ(dir.Entries().size(), 1u);
}

TEST(jitter, gcc_cache_bad_manifest_recovery_preserves_live_image) {
    JitCacheTestDir dir;
    auto cfg = CacheCompileConfig();
    FakeluaStateGuard live(dir.Config());
    CompileString(live.GetState(), kCacheSource, cfg);
    auto entries = dir.Entries();
    ASSERT_EQ(entries.size(), 1u);
    for (const auto &bad_manifest: {std::string("not a manifest"), std::string(64, '0') + "\n10001\n"}) {
        {
            std::ofstream out(entries[0] / "manifest", std::ios::trunc);
            out << bad_manifest;
        }
        FakeluaStateGuard repaired(dir.Config());
        CompileString(repaired.GetState(), kCacheSource, cfg);
        CheckCacheState(repaired.GetState());
        CheckCacheState(live.GetState());
        EXPECT_EQ(dir.Entries().size(), 1u);
    }
    // Deleting the persistent image must not affect the private mapped copy.
    std::filesystem::remove(entries[0] / "image");
    CheckCacheState(live.GetState());
    FakeluaStateGuard repaired(dir.Config());
    CompileString(repaired.GetState(), kCacheSource, cfg);
    CheckCacheState(repaired.GetState());
    CheckCacheState(live.GetState());
    EXPECT_EQ(dir.Entries().size(), 1u);
}

TEST(jitter, gcc_cache_invalidation_corruption_and_partial_entry) {
    JitCacheTestDir dir;
    auto cfg = CacheCompileConfig();
    auto compile = [&](const std::string &source) {
        FakeluaStateGuard s(dir.Config());
        CompileString(s.GetState(), source, cfg);
        CheckCacheState(s.GetState());
    };
    compile(kCacheSource);
    auto entries = dir.Entries();
    ASSERT_EQ(entries.size(), 1u);
    {
        std::ofstream corrupt(entries[0] / "image", std::ios::trunc);
        corrupt << "broken";
    }
    compile(kCacheSource);
    EXPECT_GT(std::filesystem::file_size(entries[0] / "image"), 100u);
    std::filesystem::remove(entries[0] / "manifest");
    compile(kCacheSource);
    ASSERT_TRUE(std::filesystem::exists(entries[0] / "manifest"));
    cfg.debug_mode = true;
    compile(kCacheSource);
    EXPECT_EQ(dir.Entries().size(), 2u);
    cfg.debug_mode = false;
    compile(kCacheSource + ReadLuaSource("./jit/test_gcc_cache_extra_function.lua"));
    EXPECT_EQ(dir.Entries().size(), 3u);
    auto disabled = dir.Config();
    disabled.gcc_config.enable_cache = false;
    FakeluaStateGuard s(disabled);
    CompileString(s.GetState(), kCacheSource + "\n-- disabled\n", cfg);
    CheckCacheState(s.GetState());
    EXPECT_EQ(dir.Entries().size(), 3u);
}

TEST(jitter, gcc_cache_unavailable_directory_falls_back) {
    JitCacheTestDir dir;
    auto config = dir.Config();
    auto file = dir.path / "not_a_directory";
    {
        std::ofstream out(file);
        out << "x";
    }
    config.gcc_config.cache_directory = file.string();
    FakeluaStateGuard s(config);
    CompileString(s.GetState(), kCacheSource, CacheCompileConfig());
    CheckCacheState(s.GetState());
    EXPECT_EQ(dir.Entries().size(), 0u);
}

TEST(jitter, gcc_cache_thread_race_private_mutable_statics) {
    JitCacheTestDir dir;
    std::atomic<int> ready{0}, failures{0};
    std::vector<std::thread> threads;
    for (int i = 0; i < 8; ++i)
        threads.emplace_back([&] {
            ++ready;
            while (ready.load() != 8) std::this_thread::yield();
            try {
                FakeluaStateGuard s(dir.Config());
                CompileString(s.GetState(), kCacheSource, CacheCompileConfig());
                for (int j = 0; j < 100; ++j) {
                    int64_t n = 0;
                    Call(s.GetState(), JIT_GCC, "cache_run", n, j);
                    if (n != j + 3) ++failures;
                }
            } catch (...) {
                ++failures;
            }
        });
    for (auto &thread: threads) thread.join();
    EXPECT_EQ(failures.load(), 0);
    EXPECT_EQ(dir.Entries().size(), 1u);
}
#if !defined(_WIN32)
TEST(jitter, gcc_cache_process_race_and_reuse) {
    JitCacheTestDir dir;
    std::vector<pid_t> children;
    for (int i = 0; i < 4; ++i) {
        pid_t pid = fork();
        ASSERT_GE(pid, 0);
        if (pid == 0) {
            try {
                int result;
                {
                    FakeluaStateGuard s(dir.Config());
                    CompileString(s.GetState(), kCacheSource, CacheCompileConfig());
                    int64_t n = 0;
                    Call(s.GetState(), JIT_GCC, "cache_run", n, 9);
                    result = n == 12 ? 0 : 2;
                }
                _exit(result);
            } catch (...) {
                _exit(3);
            }
        }
        children.push_back(pid);
    }
    for (auto pid: children) {
        int status = 0;
        ASSERT_EQ(waitpid(pid, &status, 0), pid);
        ASSERT_TRUE(WIFEXITED(status));
        EXPECT_EQ(WEXITSTATUS(status), 0);
    }
    EXPECT_EQ(dir.Entries().size(), 1u);
    FakeluaStateGuard s(dir.Config());
    CompileString(s.GetState(), kCacheSource, CacheCompileConfig());
    CheckCacheState(s.GetState());
}
#endif

#endif

TEST(jitter, gcc_cache_dependency_and_compiler_invalidation) {
    JitCacheTestDir dir;
    auto config = dir.Config().gcc_config;
    const auto source = (dir.path / "input.c").string();
    const auto header = (dir.path / "header.h").string();
    const auto deps = (dir.path / "input.d").string();
    const auto binary = (dir.path / "output.so").string();
    const auto restored = (dir.path / "restored.so").string();
    {
        std::ofstream out(source);
        out << "source";
    }
    {
        std::ofstream out(header);
        out << "first header";
    }
    auto make_path = [](const std::string &path) {
        std::string escaped;
        for (char c: path) {
            if (c == ' ' || c == '#' || c == '\\') escaped += '\\';
            if (c == '$') escaped += '$';
            escaped += c;
        }
        return escaped;
    };
    {
        std::ofstream out(deps);
        out << "flua: " << make_path(source) << " " << make_path(header) << "\n";
    }
    {
        std::ofstream out(binary, std::ios::binary);
        out << "compiled bytes";
    }
#if defined(__APPLE__)
    const char *compiler = "clang";
#else
    const char *compiler = "gcc";
#endif
#if !defined(_WIN32)
    // Abrupt process exit: leave a held OS lock, partial entry and staging data.
    // The next writer must recover without relying on destructor cleanup.
    int ready[2];
    ASSERT_EQ(pipe(ready), 0);
    auto child = fork();
    ASSERT_GE(child, 0);
    if (child == 0) {
        close(ready[0]);
        try {
            GccCache cache(config, compiler, "the generated C", false);
            cache.Publish(binary, deps, source);
            for (const auto &entry: dir.Entries()) {
                std::filesystem::remove(entry / "manifest");
                std::filesystem::create_directory(entry.string() + ".tmp");
            }
            const char mark = 'x';
            if (write(ready[1], &mark, 1) != 1) {
                _exit(4);
            }
            _exit(0);
        } catch (...) {
            _exit(3);
        }
    }
    close(ready[1]);
    char mark = 0;
    ASSERT_EQ(read(ready[0], &mark, 1), 1);
    close(ready[0]);
    int status = 0;
    ASSERT_EQ(waitpid(child, &status, 0), child);
    ASSERT_TRUE(WIFEXITED(status));
    ASSERT_EQ(WEXITSTATUS(status), 0);
#endif
    {
        GccCache cache(config, compiler, "the generated C", false);
        EXPECT_FALSE(cache.Restore(restored));
        cache.Publish(binary, deps, source);
    }
    ASSERT_EQ(dir.Entries().size(), 1u);
    EXPECT_FALSE(std::filesystem::exists(dir.Entries()[0].string() + ".tmp"));
    {
        GccCache cache(config, compiler, "the generated C", false);
        EXPECT_TRUE(cache.Restore(restored));
    }
    {
        GccCache cache(config, "fakelua_no_such_compiler", "the generated C", false);
        EXPECT_FALSE(cache.Restore(restored));
    }
    {
        std::ofstream out(header);
        out << "other header";
    }
    {
        GccCache cache(config, compiler, "the generated C", false);
        EXPECT_FALSE(cache.Restore(restored));
    }
    EXPECT_EQ(dir.Entries().size(), 0u);
}

#if !defined(FAKELUA_TEST_NO_GCC_CACHE)
TEST(jitter, gcc_cache_failed_compile_does_not_publish) {
    JitCacheTestDir dir;

    struct RestoreCompiler {
        bool present = std::getenv("FAKELUA_CC") != nullptr;
        std::string value = present ? std::getenv("FAKELUA_CC") : "";

        ~RestoreCompiler() {
            SetTestEnv("FAKELUA_CC", present ? value.c_str() : nullptr);
        }
    } restore;

    SetTestEnv("FAKELUA_CC", "fakelua_nonexistent_cache_compiler");
    {
        FakeluaStateGuard s(dir.Config());
        EXPECT_THROW(CompileString(s.GetState(), kCacheSource, CacheCompileConfig()), std::exception);
    }
    EXPECT_EQ(dir.Entries().size(), 0u);
    SetTestEnv("FAKELUA_CC", nullptr);
    FakeluaStateGuard s(dir.Config());
    CompileString(s.GetState(), kCacheSource, CacheCompileConfig());
    CheckCacheState(s.GetState());
    EXPECT_EQ(dir.Entries().size(), 1u);
}

#endif// FAKELUA_TEST_NO_GCC_CACHE


TEST(jitter, gcc_cache_rejects_open_toolchains_and_disabled_configuration) {
    CacheArtifactFixture f;
    auto original = f.dir.Config().gcc_config;
    for (int policy = 0; policy < 4; ++policy) {
        SCOPED_TRACE(policy);
        auto cfg = original;
        if (policy == 0) cfg.enable_cache = false;
        if (policy == 1) cfg.include_paths.push_back(f.dir.path.string());
        if (policy == 2) cfg.library_paths.push_back(f.dir.path.string());
        if (policy == 3) cfg.libraries.push_back("user_library");
        GccCache cache(cfg, f.compiler, "configuration policy", false);
        cache.Publish(f.binary, f.deps, f.source);
        EXPECT_FALSE(cache.Restore(f.restored));
        cache.Invalidate();
        cache.Release();
        EXPECT_FALSE(cache.Restore(f.restored));
    }
    EXPECT_TRUE(f.dir.Entries().empty());
    for (auto name: {"CPATH", "C_INCLUDE_PATH", "LIBRARY_PATH", "COMPILER_PATH", "GCC_EXEC_PREFIX", "CCC_OVERRIDE_OPTIONS", "CLANG_CONFIG_FILE_SYSTEM_DIR", "CLANG_CONFIG_FILE_USER_DIR"}) {
        SCOPED_TRACE(name);
        CacheTestEnvironment env;
        env.Set(name, f.dir.path.string());
        GccCache cache(original, f.compiler, "search path policy", false);
        cache.Publish(f.binary, f.deps, f.source);
        EXPECT_FALSE(cache.Restore(f.restored));
        EXPECT_TRUE(f.dir.Entries().empty());
    }
}
TEST(jitter, gcc_cache_manifest_validation_and_republication) {
    CacheArtifactFixture f;
    const std::vector<std::string> manifests{
            "", "short\n1\n", std::string(64, '0') + "\n0\n", std::string(64, '0') + "\n10001\n", std::string(64, '0') + "\n1\n", std::string(64, '0') + "\n1\n\"missing-header\" missing-hash\n"};
    for (const auto &manifest: manifests) {
        SCOPED_TRACE(manifest);
        f.Publish("manifest validation", 0);
        ASSERT_EQ(f.dir.Entries().size(), 1u);
        const auto entry = f.dir.Entries().at(0);
        std::ofstream(entry / "manifest", std::ios::binary | std::ios::trunc) << manifest;
        EXPECT_FALSE(f.Restore("manifest validation", 0));
        EXPECT_FALSE(std::filesystem::exists(entry));
        EXPECT_FALSE(std::filesystem::exists(f.restored));
    }
    f.Publish("manifest validation", 0);
    ASSERT_TRUE(f.Restore("manifest validation", 0));
    std::ifstream restored(f.restored, std::ios::binary);
    EXPECT_EQ(std::string(std::istreambuf_iterator<char>(restored), {}), "test artifact bytes");
}

TEST(jitter, gcc_cache_publish_io_failures_do_not_leave_partial_entries) {
    CacheArtifactFixture f;
    std::ifstream original_deps(f.deps);
    const std::string dependency_rule(std::istreambuf_iterator<char>(original_deps), {});
    original_deps.close();
    auto cfg = f.dir.Config().gcc_config;
    {
        GccCache cache(cfg, f.compiler, "publication failures", false);
        cache.Publish(f.binary + ".missing", f.deps, f.source);
        cache.Publish(f.binary, f.deps + ".missing", f.source);
        cache.Publish(f.binary, f.deps, f.source + ".missing");
        std::ofstream(f.deps, std::ios::trunc) << "not a dependency rule";
        cache.Publish(f.binary, f.deps, f.source);
        EXPECT_FALSE(cache.Restore(f.restored));
    }
    EXPECT_TRUE(f.dir.Entries().empty());
    // A failed destination write is a miss, never a half-successful restore.
    std::ofstream(f.deps, std::ios::trunc) << dependency_rule;
    f.Publish("write failure", 0);
    ASSERT_EQ(f.dir.Entries().size(), 1u);
    std::filesystem::create_directory(f.restored);
    {
        GccCache cache(cfg, f.compiler, "write failure", false);
        EXPECT_FALSE(cache.Restore(f.restored));
    }
    EXPECT_TRUE(f.dir.Entries().empty());
    std::filesystem::remove(f.restored);
    f.Publish("write failure", 0);
    EXPECT_TRUE(f.Restore("write failure", 0));
}

TEST(jitter, gcc_cache_environment_and_debug_mode_separate_keys) {
    CacheArtifactFixture f;
    CacheTestEnvironment original_environment;
    original_environment.Set("SOURCE_DATE_EPOCH", "111111111");
    f.Publish("key separation", 0);
    ASSERT_TRUE(f.Restore("key separation", 0));
    {
        CacheTestEnvironment env;
        env.Set("SOURCE_DATE_EPOCH", "123456789");
        EXPECT_FALSE(f.Restore("key separation", 0));
    }
    auto cfg = f.dir.Config().gcc_config;
    {
        GccCache debug(cfg, f.compiler, "key separation", true);
        EXPECT_FALSE(debug.Restore(f.restored));
    }
    EXPECT_TRUE(f.Restore("key separation", 0));
}

#if !defined(_WIN32)
TEST(jitter, gcc_cache_noncompiler_and_wrapper_are_not_persisted) {
    CacheArtifactFixture f;
    auto cfg = f.dir.Config().gcc_config;
    const auto wrapper = f.dir.path / "gcc-wrapper";
    std::ofstream(wrapper) << "#!/bin/sh\nexit 99\n";
    std::filesystem::permissions(wrapper, std::filesystem::perms::owner_all);
    for (const auto &compiler: {wrapper.string(), std::string("/bin/true")}) {
        SCOPED_TRACE(compiler);
        GccCache cache(cfg, compiler, "untrusted compiler", false);
        cache.Publish(f.binary, f.deps, f.source);
        EXPECT_FALSE(cache.Restore(f.restored));
    }
    EXPECT_TRUE(f.dir.Entries().empty());
}
#endif

TEST(jitter, gcc_cache_binary_literal_strings_all_backends) {
    JitCacheTestDir dir;
    std::string source = ReadLuaSource("./jit/test_gcc_cache_all_byte_escapes_and_trigraph.lua");
    std::string all_bytes;
    std::string expected;
    for (int i = 0; i < 256; ++i) {
        all_bytes += std::format("\\{:03d}", i);
        expected += static_cast<char>(i);
    }
    source.replace(source.find("__ALL_BYTES__"), std::string("__ALL_BYTES__").size(), all_bytes);
    source += ReadLuaSource("./jit/test_jit_gcc_cache_binary_key_and_collisions.lua");
    CompileConfig cfg;
    cfg.debug_mode = false;
    for (int instance = 0; instance < 2; ++instance) {
        FakeluaStateGuard s(dir.Config());
        CompileString(s.GetState(), source, cfg);
        for (auto type: {JIT_TCC, JIT_GCC, JIT_INTERP}) {
            std::string result;
            Call(s.GetState(), type, "cache_all_bytes", result);
            EXPECT_EQ(result, expected);
            Call(s.GetState(), type, "cache_trigraph", result);
            EXPECT_EQ(result, std::string("?") + "?/");
            int64_t value = 0;
            Call(s.GetState(), type, "cache_binary_key", value, std::string("a\0b", 3));
            EXPECT_EQ(value, 42);
            Call(s.GetState(), type, "cache_binary_static", value);
            EXPECT_EQ(value, 42);
            Call(s.GetState(), type, "cache_collisions", value);
            EXPECT_EQ(value, 1112);
        }
    }
}

TEST(jitter, fixed_prefix_vararg_expansion_and_missing_parameters) {
    FakeluaStateGuard state;
    CompileFile(state.GetState(), "./jit/test_vararg_expansion_boundaries.lua", {});
    for (auto backend: AllJitTypes()) {
        int64_t result = 0;
        Call(state.GetState(), backend, "test_vararg_expansion_boundaries", result);
        EXPECT_EQ(result, 1) << JitTypeName(backend);
    }
}

TEST(jitter, nested_multivalue_returns_preserve_arity_when_math_specialization_is_ineligible) {
    FakeluaStateGuard state;
    CompileString(state.GetState(), ReadLuaSource("./jit/test_jit_nested_multivalue_returns_arity.lua"),
                  {});
    for (auto backend: AllJitTypes()) {
        int64_t result = 0;
        Call(state.GetState(), backend, "nested_multivalue_contracts", result);
        EXPECT_EQ(result, 1) << JitTypeName(backend);
    }
}
#if !defined(_WIN32)
TEST(jitter, gcc_cache_makefile_dependencies_with_escaped_names_and_line_endings) {
    CacheArtifactFixture fixture;
    std::vector<std::filesystem::path> headers;
    for (const std::string name: {"space header.h", "tab\theader.h", "hash#header.h", "colon:header.h", "back\\slash.h"}) {
        headers.push_back(fixture.dir.path / name);
        std::ofstream(headers.back()) << "original dependency";
    }
    auto escape = [](const std::string &path) {
        std::string result;
        for (char ch: path) {
            if (ch == ' ' || ch == '\t' || ch == '#' || ch == ':' || ch == '\\') result += '\\';
            result += ch;
        }
        return result;
    };
    {
        std::ofstream dependencies(fixture.deps, std::ios::binary);
        dependencies << "image: " << escape(fixture.source);
        for (size_t i = 0; i < headers.size(); ++i) {
            dependencies << (i % 2 ? " \\\r\n " : " \\\n ") << escape(headers[i].string());
        }
        dependencies << '\n';
    }
    for (size_t i = 0; i < headers.size(); ++i) {
        const std::string key = "escaped-dependency-" + std::to_string(i);
        fixture.Publish(key, 0);
        ASSERT_TRUE(fixture.Restore(key, 0));
        std::ofstream(headers[i], std::ios::trunc) << "changed dependency";
        EXPECT_FALSE(fixture.Restore(key, 0));
        std::ofstream(headers[i], std::ios::trunc) << "original dependency";
    }
}
#endif

TEST(jitter, call_site_cache_invalidation_and_multi_state_isolation) {
    JitCacheTestDir dir;
    {
        FakeluaStateGuard guard(dir.Config());
        State *s = guard.GetState();
        RegisterNativeFunction(s, "host_scale", false, std::function<int64_t(State *, int64_t)>([](State *, int64_t x) { return x * 2; }));
        CompileString(s, ReadLuaSource("./jit/test_jit_call_site_cache_helper_module.lua"), {});
        CompileString(s, ReadLuaSource("./jit/test_jit_call_site_cache_driver_module.lua"), {});
        for (int iter = 0; iter < 5; ++iter) {
            int64_t out = 0;
            Call(s, JIT_GCC, "driver_fn", out, int64_t{3});
            EXPECT_EQ(out, 19);
        }
        int64_t exp_res = 0;
        Call(s, JIT_GCC, "call_with_trailing_expansion", exp_res, int64_t{3});
        // add_pair(3, 4)=34, add_pair(1, 13)=23, sum10(1..9, 13)=45+13=58 -> 34+23+58=115
        EXPECT_EQ(exp_res, 115);
        // Override both Lua helper_fn and native host_scale: cached FlCallCache sites must refresh.
        RegisterNativeFunction(s, "host_scale", false, std::function<int64_t(State *, int64_t)>([](State *, int64_t x) { return x * 100; }));
        CompileString(s, ReadLuaSource("./jit/test_jit_call_site_cache_helper_redefined.lua"), {});
        int64_t updated = 0;
        Call(s, JIT_GCC, "driver_fn", updated, int64_t{3});
        EXPECT_EQ(updated, 1303);
    }

    // Two sequential states compiling identical Lua source with GCC cache enabled must isolate targets via unique Vm versions.
    const std::string shared_src = ReadLuaSource("./jit/test_jit_call_site_cache_shared_dispatch.lua");
    FakeluaStateGuard g1(dir.Config());
    FakeluaStateGuard g2(dir.Config());
    RegisterNativeFunction(g1.GetState(), "multi_nat", false, std::function<int64_t(State *, int64_t)>([](State *, int64_t x) { return x + 10; }));
    RegisterNativeFunction(g2.GetState(), "multi_nat", false, std::function<int64_t(State *, int64_t)>([](State *, int64_t x) { return x + 200; }));
    CompileString(g1.GetState(), shared_src, {});
    int64_t r1 = 0;
    Call(g1.GetState(), JIT_GCC, "cached_dispatch", r1, int64_t{5});
    EXPECT_EQ(r1, 16);

    CompileString(g2.GetState(), shared_src, {});
    int64_t r2 = 0;
    Call(g2.GetState(), JIT_GCC, "cached_dispatch", r2, int64_t{5});
    EXPECT_EQ(r2, 206);
}

TEST(jitter, multi_module_active_loc_across_pcall_and_errors) {
    FakeluaStateGuard guard;
    State *s = guard.GetState();
    CompileString(s, ReadLuaSource("./jit/test_jit_multi_module_leaf_module.lua"), {});
    CompileString(s, ReadLuaSource("./jit/test_jit_multi_module_caller_module.lua"), {});

    for (auto backend: AllJitTypes()) {
        int64_t ret = 0;
        try {
            Call(s, backend, "mod_caller_recovered", ret, int64_t{7});
            FAIL() << "expected exception on " << JitTypeName(backend);
        } catch (const FakeluaException &e) {
            const std::string what = e.what();
            EXPECT_NE(what.find("caller_boom"), std::string::npos) << what;
            // GCC 不写语句行，报 mod_caller_recovered 的定义行。TCC 和解释器是 error() 那一行。
            const char *line = (backend == JIT_GCC || backend == JIT_LLVM) ? ":2" : ":8";
            EXPECT_NE(what.find(line), std::string::npos) << what;
        }
    }
}

TEST(jitter, captured_int_var_or_param_reassigned_to_float_never_reads_int_bits) {
    FakeluaStateGuard guard;
    State *s = guard.GetState();
    RegisterNativeFunction(s, "dyn_width", false, std::function<double(State *)>([](State *) { return 300.5; }));
    CompileString(s, ReadLuaSource("./jit/test_jit_captured_int_reassigned_to_float.lua"), {});

    for (auto backend: AllJitTypes()) {
        double r1 = 0.0;
        Call(s, backend, "chart_like", r1, int64_t{0});
        EXPECT_DOUBLE_EQ(r1, 547.0) << JitTypeName(backend);

        double r2 = 0.0;
        Call(s, backend, "captured_local_reassigned_float", r2);
        EXPECT_DOUBLE_EQ(r2, 8.5) << JitTypeName(backend);
    }
}

TEST(jitter, top_level_iife_mutable_upvalue_survives_reset_across_backends) {
    for (auto backend: AllJitTypes()) {
        FakeluaStateGuard guard;
        State *s = guard.GetState();
        CompileConfig cfg{};
        cfg.disable_jit[JIT_TCC] = (backend != JIT_TCC);
        cfg.disable_jit[JIT_GCC] = (backend != JIT_GCC);
        cfg.disable_jit[JIT_INTERP] = (backend != JIT_INTERP);

        CompileString(s, ReadLuaSource("./jit/test_jit_top_level_iife_saved_table.lua"), cfg);

        int64_t ok = 0;
        Call(s, backend, "save_runtime_table", ok, std::string("frame1"), int64_t{32});
        EXPECT_EQ(ok, 1) << JitTypeName(backend);

        // Allocate churn in another top-level Call (which triggers Reset() on temp_heap)
        CompileString(s, ReadLuaSource("./jit/test_jit_top_level_iife_churn_arena.lua"), cfg);
        int64_t churn_len = 0;
        Call(s, backend, "churn_arena", churn_len);
        EXPECT_GT(churn_len, 0) << JitTypeName(backend);

        std::string out;
        Call(s, backend, "read_saved_table", out);
        EXPECT_EQ(out, "frame1_outer:frame1_inner:47") << JitTypeName(backend);
    }
}

TEST(jitter, active_self_reload_and_anon_closure_module_keep_code_alive) {
    for (auto backend: AllJitTypes()) {
        FakeluaStateGuard guard;
        State *s = guard.GetState();
        CompileConfig cfg{};
        cfg.debug_mode = false;
        cfg.disable_jit[JIT_TCC] = (backend != JIT_TCC);
        cfg.disable_jit[JIT_GCC] = (backend != JIT_GCC);
        cfg.disable_jit[JIT_INTERP] = (backend != JIT_INTERP);

        // 1) Anonymous-closure-only file exported via NativeObject must survive subsequent module loads
        NativeObject *holder = GetNativeObjectManager(s).GlobalCreate("closure_holder", "Holder", 100);
        ASSERT_NE(holder, nullptr);
        holder->SetId(202);
        EXPECT_EQ(GetNativeObjectManager(s).Get("Holder", 100), nullptr);
        EXPECT_EQ(GetNativeObjectManager(s).Get("Holder", 202), holder);

        CompileString(s, ReadLuaSource("./jit/test_jit_install_exported_anon_closure.lua"), cfg);

        // Second file also defines __fl_func_1 and overwrites install_exported while running via host callback
        RegisterNativeFunction(s, "host_reload_fn", false, std::function<int64_t(State *)>([cfg](State *st) -> int64_t {
            CompileString(st, ReadLuaSource("./jit/test_jit_reload_anon_closure_module.lua"), cfg);
            return 5;
        }));

        CompileString(s, ReadLuaSource("./jit/test_jit_self_reloader_calls_host_reload.lua"), cfg);

        int64_t first = 0;
        Call(s, backend, "self_reloader", first);
        EXPECT_EQ(first, 45) << JitTypeName(backend);

        int64_t second = 0;
        Call(s, backend, "self_reloader", second);
        EXPECT_EQ(second, 1009) << JitTypeName(backend);

        EXPECT_TRUE(GetNativeObjectManager(s).DestroySingle("Holder", 202));
        EXPECT_EQ(GetNativeObjectManager(s).Get("Holder", 202), nullptr);
    }
}


TEST(jitter, tcc_freestanding_math_string_vararg_closure_table) {
    // TCC JIT must compile and run without any host C headers or libtcc1.a from
    // the build tree. Covers math, string, vararg, closure, table, and os.clock.
    FakeluaStateGuard guard;
    State *s = guard.GetState();
    CompileConfig cfg{};
    cfg.debug_mode = false;
    cfg.disable_jit[JIT_TCC] = false;
    cfg.disable_jit[JIT_GCC] = true;
    cfg.disable_jit[JIT_INTERP] = true;

    CompileString(s, ReadLuaSource("./jit/test_jit_tcc_freestanding_smoke.lua"), cfg);

    std::string sret;
    double mret = 0;
    int64_t vret = 0;
    int64_t addret = 0;
    int64_t tlen = 0;
    int64_t clk_ok = 0;
    int64_t time_ok = 0;
    Call(s, JIT_TCC, "portable_smoke", std::tie(sret, mret, vret, addret, tlen, clk_ok, time_ok));
    EXPECT_EQ(sret, "XY1");
    EXPECT_DOUBLE_EQ(mret, 0.0 + 8.0 + 3.0 + 3.0);
    EXPECT_EQ(vret, 10);
    EXPECT_EQ(addret, 15);
    EXPECT_EQ(tlen, 3);
    EXPECT_EQ(clk_ok, 1);
    EXPECT_EQ(time_ok, 1);
}


#ifndef _WIN32
TEST(jit, gcc_cache_hit_direct_copy_and_corrupt_invalidation) {
    const auto cache_dir = std::filesystem::temp_directory_path() /
                           ("fakelua_gcc_cache_test_" + std::to_string(::getpid()));
    std::filesystem::remove_all(cache_dir);
    std::filesystem::create_directories(cache_dir);

    const char *prev_cache = std::getenv("FAKELUA_GCC_CACHE");
    const std::string saved_cache = prev_cache ? prev_cache : "";
    ::setenv("FAKELUA_GCC_CACHE", cache_dir.c_str(), 1);
    struct EnvRestore {
        const char *prev;
        std::string saved;
        std::filesystem::path dir;
        ~EnvRestore() {
            if (prev) ::setenv("FAKELUA_GCC_CACHE", saved.c_str(), 1);
            else ::unsetenv("FAKELUA_GCC_CACHE");
            std::error_code ec;
            std::filesystem::remove_all(dir, ec);
        }
    } guard{prev_cache, saved_cache, cache_dir};

    const std::string src = ReadLuaSource("./jit/test_gcc_cache_hit_and_corrupt.lua");

    auto run_once = [&]() -> int64_t {
        FakeluaStateGuard st;
        CompileString(st.GetState(), src, {});
        int64_t out = 0;
        Call(st.GetState(), JIT_GCC, "add_cached", out, int64_t(10), int64_t(20));
        return out;
    };

    // 1st compile: miss -> build & publish cache
    EXPECT_EQ(run_once(), 72);
    // 2nd compile: hit -> direct image path claimed
    EXPECT_EQ(run_once(), 72);
    // 3rd compile: hit -> direct image path already claimed in this process -> copy fallback
    EXPECT_EQ(run_once(), 72);

    // Corrupt cached image file to exercise cache invalidation + recompile fallback
    for (auto &ent: std::filesystem::recursive_directory_iterator(cache_dir)) {
        if (ent.is_regular_file() && ent.path().filename() == "image") {
            std::ofstream ofs(ent.path(), std::ios::trunc | std::ios::binary);
            ofs << "corrupt_shared_object_bytes";
        }
    }
    EXPECT_EQ(run_once(), 72);
}
#endif

// RestoreForLoad / TryClaimPublishedImage: direct cached-image claim on the first
// load of a published image, byte-copy fallback once the path is already claimed,
// and cache misses for keys that were never published.
TEST(jitter, gcc_cache_restore_for_load_direct_claim_then_copy_fallback) {
    CacheArtifactFixture f;
    auto cfg = f.dir.Config().gcc_config;
    cfg.cache_max_entries = 4;

    {
        GccCache missing(cfg, f.compiler, "never published key", false);
        std::string load_path = "stale";
        bool is_direct = true;
        EXPECT_FALSE(missing.RestoreForLoad(f.restored, load_path, is_direct));
        EXPECT_TRUE(load_path.empty());
        EXPECT_FALSE(is_direct);
        EXPECT_TRUE(missing.TryClaimPublishedImage().empty());
    }

    {
        GccCache publisher(cfg, f.compiler, "direct claim key", false);
        publisher.Publish(f.binary, f.deps, f.source);
        const std::string claimed = publisher.TryClaimPublishedImage();
#if defined(_WIN32)
        // Direct cached-image loading is disabled on Windows because loaded DLLs lock the file.
        EXPECT_TRUE(claimed.empty());
#else
        EXPECT_FALSE(claimed.empty());
        EXPECT_EQ(std::filesystem::path(claimed).filename(), "image");
        // The published image path can be claimed only once per process.
        EXPECT_TRUE(publisher.TryClaimPublishedImage().empty());
#endif
    }

    const std::string first_dest = (f.dir.path / "load-first.so").string();
    const std::string second_dest = (f.dir.path / "load-second.so").string();
    {
        GccCache loader(cfg, f.compiler, "direct claim key", false);
        std::string load_path;
        bool is_direct = false;
        ASSERT_TRUE(loader.RestoreForLoad(first_dest, load_path, is_direct));
        // Already claimed by TryClaimPublishedImage above (or always copy on Windows).
        EXPECT_FALSE(is_direct);
        EXPECT_EQ(load_path, first_dest);
        EXPECT_TRUE(std::filesystem::exists(first_dest));
    }

    std::error_code rm_ec;
    std::filesystem::remove(first_dest, rm_ec);
    f.Publish("fresh claim key", 4);
    {
        GccCache loader(cfg, f.compiler, "fresh claim key", false);
        std::string load_path;
        bool is_direct = false;
        bool ensured = false;
        ASSERT_TRUE(loader.RestoreForLoad(first_dest, load_path, is_direct, [&]() { ensured = true; }));
#if defined(_WIN32)
        EXPECT_FALSE(is_direct);
        EXPECT_TRUE(ensured);
        EXPECT_EQ(load_path, first_dest);
        EXPECT_TRUE(std::filesystem::exists(first_dest));
#else
        EXPECT_TRUE(is_direct);
        EXPECT_FALSE(ensured);
        EXPECT_EQ(std::filesystem::path(load_path).filename(), "image");
#endif
    }
    {
        std::string load_path;
        bool is_direct = false;
        bool ensured = false;
        GccCache again(cfg, f.compiler, "fresh claim key", false);
        ASSERT_TRUE(again.RestoreForLoad(second_dest, load_path, is_direct, [&]() { ensured = true; }));
        EXPECT_FALSE(is_direct);
        EXPECT_TRUE(ensured);
        EXPECT_EQ(load_path, second_dest);
        EXPECT_TRUE(std::filesystem::exists(second_dest));
    }
}

// With an empty cache_directory the cache lives under <tmp>/fakelua/cache[/uid-N].
TEST(jitter, gcc_cache_empty_directory_uses_default_temp_root) {
    CacheArtifactFixture f;
    CacheTestEnvironment env;
    for (auto name: {"TMPDIR", "TMP", "TEMP"}) env.Set(name, f.dir.path.string());
    auto cfg = f.dir.Config().gcc_config;
    cfg.cache_directory.clear();
    cfg.cache_max_entries = 4;
    {
        GccCache cache(cfg, f.compiler, "default root key", false);
        cache.Publish(f.binary, f.deps, f.source);
    }
    GccCache reader(cfg, f.compiler, "default root key", false);
    EXPECT_TRUE(reader.Restore(f.restored));
    EXPECT_TRUE(std::filesystem::exists(f.restored));
    auto root = f.dir.path / "fakelua" / "cache";
#if !defined(_WIN32)
    root /= "uid-" + std::to_string(getuid());
#endif
    EXPECT_TRUE(std::filesystem::is_directory(root));
}

#if defined(FAKELUA_ENABLE_LLVM)
TEST(jitter, llvm_jit_runs_debug_and_release_modes) {
    for (bool debug: {true, false}) {
        SCOPED_TRACE(debug);
        StateConfig scfg;
        scfg.log_level = LogLevel::Off;
        FakeluaStateGuard guard(scfg);
        State *s = guard.GetState();
        ASSERT_NE(s, nullptr);

        CompileConfig cfg;
        cfg.debug_mode = debug;
        for (int i = 0; i < JIT_MAX; ++i) {
            cfg.disable_jit[i] = (i != static_cast<int>(JIT_LLVM));
        }
        CompileFile(s, "./basic/test_llvm_jit_release_and_debug.lua", cfg);

        int64_t ret = 0;
        Call(s, JIT_LLVM, "LlvmJitModes.run_all", ret, int64_t{10});
        // fib(10)=55, sum(1..100)=5050, add(5)+add(7)=15+22=37 => 5142
        EXPECT_EQ(ret, 5142);
    }
}
#endif

static CVar CallZeroArgCVar(State *s, JITType type, const char *name) {
    auto *fn = s->GetVM().FindFunction(name);
    EXPECT_NE(fn, nullptr) << name;
    CVar v = inter::DispatchCall(s, fn->GetAddr(type), nullptr, 0, type);
    if (v.type_ == static_cast<int>(VarType::Multi)) {
        v = inter::GetMultiCVarElement(v, 0);
    }
    return v;
}

TEST(jitter, redefine_function_retains_saved_closure_handle) {
    for (auto type: AllJitTypes()) {
        State *s = FakeluaNewState();
        ASSERT_NE(s, nullptr);
        CompileConfig cfg;
        DisableAllJit(cfg);
        cfg.disable_jit[type] = false;
        cfg.debug_mode = false;
        CompileFile(s, "./jit/test_jit_redefine_saved_closure_v1.lua", cfg);
        std::weak_ptr<JITHandle> v1_handle = s->GetVM().GetFunction("redefined_target").GetHandle(type);
        CVar saved_fn = CallZeroArgCVar(s, type, "get_saved_redefined_target");
        ASSERT_EQ(saved_fn.type_, static_cast<int>(VarType::Closure)) << JitTypeName(type);
        inter::Reset(s);
        CompileFile(s, "./jit/test_jit_redefine_saved_closure_v2.lua", cfg);
        EXPECT_FALSE(v1_handle.expired()) << JitTypeName(type);
        auto *caller = s->GetVM().FindFunction("call_saved_and_new_redefined_target");
        ASSERT_NE(caller, nullptr) << JitTypeName(type);
        CVar res = inter::DispatchCall(s, caller->GetAddr(type), &saved_fn, 1, type);
        EXPECT_EQ(inter::FakeluaToNative<int64_t>(s, res), 1) << JitTypeName(type);
        inter::Reset(s);
        FakeluaDeleteState(s);
    }
}

TEST(jitter, cross_backend_closure_call_rejected) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);

    CompileConfig tcc_cfg;
    DisableAllJit(tcc_cfg);
    tcc_cfg.disable_jit[JIT_TCC] = false;
    tcc_cfg.debug_mode = false;
    CompileFile(s, "./jit/test_jit_cross_backend_tcc_closure.lua", tcc_cfg);
    CVar tcc_adder = CallZeroArgCVar(s, JIT_TCC, "get_tcc_adder");
    CVar tcc_thrower = CallZeroArgCVar(s, JIT_TCC, "get_tcc_thrower");
    ASSERT_EQ(tcc_adder.type_, static_cast<int>(VarType::Closure));
    ASSERT_EQ(tcc_thrower.type_, static_cast<int>(VarType::Closure));
    inter::Reset(s);

    CompileConfig gcc_cfg;
    DisableAllJit(gcc_cfg);
    gcc_cfg.disable_jit[JIT_GCC] = false;
    gcc_cfg.debug_mode = false;
    CompileFile(s, "./jit/test_jit_cross_backend_gcc_caller.lua", gcc_cfg);
    CVar gcc_adder = CallZeroArgCVar(s, JIT_GCC, "get_gcc_adder");
    CVar gcc_thrower = CallZeroArgCVar(s, JIT_GCC, "get_gcc_thrower");
    ASSERT_EQ(gcc_adder.type_, static_cast<int>(VarType::Closure));
    ASSERT_EQ(gcc_thrower.type_, static_cast<int>(VarType::Closure));
    inter::Reset(s);

    CompileConfig interp_cfg;
    DisableAllJit(interp_cfg);
    interp_cfg.disable_jit[JIT_INTERP] = false;
    interp_cfg.debug_mode = false;
    CompileFile(s, "./jit/test_jit_cross_backend_interp_closure.lua", interp_cfg);
    CVar interp_adder = CallZeroArgCVar(s, JIT_INTERP, "get_interp_adder");
    CVar interp_thrower = CallZeroArgCVar(s, JIT_INTERP, "get_interp_thrower");
    ASSERT_EQ(interp_adder.type_, static_cast<int>(VarType::Closure));
    ASSERT_EQ(interp_thrower.type_, static_cast<int>(VarType::Closure));
    inter::Reset(s);

    auto check_pair = [&](JITType caller_jit, const char *fn_name, CVar foreign_adder, CVar foreign_thrower) {
        CVar args[2] = {foreign_adder, foreign_thrower};
        auto *fn = s->GetVM().FindFunction(fn_name);
        ASSERT_NE(fn, nullptr) << fn_name;
        CVar res = inter::DispatchCall(s, fn->GetAddr(caller_jit), args, 2, caller_jit);
        EXPECT_EQ(inter::FakeluaToNative<int64_t>(s, res), 1) << fn_name;
        inter::Reset(s);
    };

    // TCC rejects GCC and INTERP closures
    check_pair(JIT_TCC, "verify_tcc_same_and_reject_foreign", gcc_adder, gcc_thrower);
    check_pair(JIT_TCC, "verify_tcc_same_and_reject_foreign", interp_adder, interp_thrower);

    // GCC rejects TCC and INTERP closures
    check_pair(JIT_GCC, "verify_gcc_same_and_reject_foreign", tcc_adder, tcc_thrower);
    check_pair(JIT_GCC, "verify_gcc_same_and_reject_foreign", interp_adder, interp_thrower);

    // INTERP rejects TCC and GCC closures
    check_pair(JIT_INTERP, "verify_interp_same_and_reject_foreign", tcc_adder, tcc_thrower);
    check_pair(JIT_INTERP, "verify_interp_same_and_reject_foreign", gcc_adder, gcc_thrower);

    if (JitHostBackend(JIT_LLVM)) {
        CompileConfig llvm_cfg;
        DisableAllJit(llvm_cfg);
        llvm_cfg.disable_jit[JIT_LLVM] = false;
        llvm_cfg.debug_mode = false;
        CompileFile(s, "./jit/test_jit_cross_backend_llvm_closure.lua", llvm_cfg);
        CVar llvm_adder = CallZeroArgCVar(s, JIT_LLVM, "get_llvm_adder");
        CVar llvm_thrower = CallZeroArgCVar(s, JIT_LLVM, "get_llvm_thrower");
        ASSERT_EQ(llvm_adder.type_, static_cast<int>(VarType::Closure));
        ASSERT_EQ(llvm_thrower.type_, static_cast<int>(VarType::Closure));
        inter::Reset(s);

        // LLVM rejects TCC, GCC, and INTERP closures
        check_pair(JIT_LLVM, "verify_llvm_same_and_reject_foreign", tcc_adder, tcc_thrower);
        check_pair(JIT_LLVM, "verify_llvm_same_and_reject_foreign", gcc_adder, gcc_thrower);
        check_pair(JIT_LLVM, "verify_llvm_same_and_reject_foreign", interp_adder, interp_thrower);

        // TCC, GCC, and INTERP reject LLVM closures
        check_pair(JIT_TCC, "verify_tcc_same_and_reject_foreign", llvm_adder, llvm_thrower);
        check_pair(JIT_GCC, "verify_gcc_same_and_reject_foreign", llvm_adder, llvm_thrower);
        check_pair(JIT_INTERP, "verify_interp_same_and_reject_foreign", llvm_adder, llvm_thrower);
    }

    FakeluaDeleteState(s);
}


TEST(jitter, freestanding_no_line_directives_has_zero_preprocessor_lines) {
    FakeluaStateGuard guard;
    State *s = guard.GetState();
    CompileConfig cfg;
    cfg.emit_line_directives = false;
    cfg.aot_mode = true;
    cfg.disable_jit[JIT_GCC] = true;
    cfg.disable_jit[JIT_INTERP] = true;
    Compiler compiler(s);
    compiler.CompileFile("./jit/test_jit_freestanding_no_preprocessor.lua", cfg);

    // Re-assemble with freestanding=true, emit_line_directives=false for TCC/FakeCC-style no-preprocessor compilers.
    const std::string &gen = compiler.GetLastGeneratedCCode();
    ASSERT_FALSE(gen.empty());
    // Strip the default hosted preamble up to "// ===== Global Variables =====" to obtain c_body,
    // or verify AssembleCTranslationUnit directly on the generated body.
    const size_t body_pos = gen.find("// ===== Global Variables =====");
    ASSERT_NE(body_pos, std::string::npos);
    const std::string c_body = gen.substr(body_pos);

    CRuntimeAssemblyOptions opts;
    opts.jit_type = JIT_TCC;
    opts.freestanding = true;
    opts.emit_line_directives = false;
    const std::string tu = AssembleCTranslationUnit(c_body, opts);
    ASSERT_FALSE(tu.empty());

    std::istringstream iss(tu);
    std::string line;
    int line_no = 0;
    while (std::getline(iss, line)) {
        ++line_no;
        const size_t first = line.find_first_not_of(" \t\r");
        if (first != std::string::npos) {
            ASSERT_NE(line[first], '#') << "Unexpected preprocessor directive at line " << line_no << ": " << line;
        }
    }

    // Functional execution with emit_line_directives = false across all JIT backends.
    JitterRunHelper([](State *st, JITType type, bool debug_mode) {
        CompileFile(st, "./jit/test_jit_freestanding_no_preprocessor.lua", {.debug_mode = debug_mode, .emit_line_directives = false});
        std::string ret;
        Call(st, type, "test", ret);
        ASSERT_EQ(ret, "OK:25");
    });
}
