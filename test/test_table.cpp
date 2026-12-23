#include "jit/vm.h"
#include "state/const_string.h"
#include "state/state.h"
#include "var/var_string.h"
#include "var/var_table.h"
#include <array>
#include <gtest/gtest.h>
#include <limits>

#include "fakelua.h"
#include "native/object/native_object.h"
#include "native/table/native_table.h"
#include "test_jit.h"
#include "util/exception.h"
#include "var/var.h"
#include "var/var_multi.h"

#include <cstdint>
#include <string>

using namespace fakelua;

namespace {

// 与 native_table.cpp 的 kMaxUnpackResults 同一公式：一块临时内存装得下的 CVar 个数。
constexpr int64_t kUnpackJustOver = static_cast<int64_t>(((1024ULL * 1024ULL) - sizeof(VarMulti)) / sizeof(CVar) + 1);

template<typename... Args>
void ExpectThrowsWith(State *s, const std::string &name, const char *needle, Args &&...args) {
    for (const auto jit_type: ExceptionJitTypes()) {
        SCOPED_TRACE(::testing::Message() << "jit=" << JitTypeName(jit_type) << " fn=" << name);
        double res = 0;
        try {
            Call(s, jit_type, name, res, std::forward<Args>(args)...);
            ADD_FAILURE() << "expected throw from " << name;
        } catch (const std::exception &e) {
            const std::string msg = e.what();
            EXPECT_NE(msg.find(needle), std::string::npos) << msg;
        }
    }
}

}// namespace

TEST(test_table, test_table_insert_remove) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./table/test_table_insert_remove.lua", config);
        double res = 0;
        Call(s, jit_type, "test_table_insert_remove", res);
        EXPECT_NEAR(res, 77.0, 1e-4);
    }

    FakeluaDeleteState(s);
}

TEST(test_table, test_table_array_part) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./table/test_table_array_part.lua", config);
        int64_t res = 0;
        Call(s, jit_type, "test_table_array_part", res);
        EXPECT_EQ(res, 36864326318LL);
    }

    FakeluaDeleteState(s);
}

// 可选参数显式传 nil 与省略等价（Lua 5.4 luaL_optinteger 语义）：
// table.concat 的 i/j、table.unpack 的 i/j、table.remove 的 pos。
// 期望值由 Lua 5.4.9 参考实现校准。
TEST(test_table, test_table_optnil) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./table/test_table_optnil.lua", config);
        int64_t res = 0;
        Call(s, jit_type, "test_table_optnil", res);
        EXPECT_EQ(res, 83LL);
    }

    FakeluaDeleteState(s);
}

TEST(test_table, test_table_native_array_part) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);

    // 1. 测试直接调用 TableHelper::SetTableInt，逆序写入触发 TableArrResizeInsert -> TableArrTryResize
    CVar tbl = table::TableHelper::CreateTable(s);
    for (int64_t i = 8; i >= 2; --i) {
        table::TableHelper::SetTableInt(s, tbl, i, Var(static_cast<int64_t>(i * 10)));
    }
    table::TableHelper::SetTableInt(s, tbl, 100, Var(int64_t{1000}));
    table::TableHelper::SetTableInt(s, tbl, 1, Var(int64_t{10}));

    EXPECT_EQ(table::TableHelper::GetTableInt(s, tbl, 1).data_.i, 10);
    EXPECT_EQ(table::TableHelper::GetTableInt(s, tbl, 2).data_.i, 20);
    EXPECT_EQ(table::TableHelper::GetTableInt(s, tbl, 8).data_.i, 80);
    EXPECT_EQ(table::TableHelper::GetTableInt(s, tbl, 100).data_.i, 1000);
    EXPECT_EQ(table::TableHelper::GetTableLen(tbl), 8);

    // 2. 桶模式下的 TableArrResizeInsert
    CVar tbl2 = table::TableHelper::CreateTable(s);
    for (int64_t i = 30; i >= 2; --i) {
        table::TableHelper::SetTableInt(s, tbl2, i, Var(static_cast<int64_t>(i)));
    }
    table::TableHelper::SetTableInt(s, tbl2, 1, Var(int64_t{1}));
    EXPECT_EQ(table::TableHelper::GetTableLen(tbl2), 30);
    EXPECT_EQ(table::TableHelper::GetTableInt(s, tbl2, 1).data_.i, 1);
    EXPECT_EQ(table::TableHelper::GetTableInt(s, tbl2, 30).data_.i, 30);

    // 3. 带数组空洞的表导出到 VarInterface（覆盖 fakelua.cpp 中 av.Type() == VarType::Nil）
    CVar tbl3 = table::TableHelper::CreateTable(s);
    table::TableHelper::SetTableInt(s, tbl3, 1, Var(int64_t{100}));
    table::TableHelper::SetTableInt(s, tbl3, 2, Var(int64_t{200}));
    table::TableHelper::SetTableInt(s, tbl3, 2, Var());
    VarInterface *vi = inter::FakeluaToNativeObj(s, tbl3);
    ASSERT_NE(vi, nullptr);
    delete vi;

    FakeluaDeleteState(s);
}

TEST(test_table, test_table_concat) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./table/test_table_concat.lua", config);
        double res = 0;
        Call(s, jit_type, "test_table_concat", res);
        EXPECT_NEAR(res, 100.0, 1e-4);
    }

    FakeluaDeleteState(s);
}

TEST(test_table, test_table_pack_unpack) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./table/test_table_pack_unpack.lua", config);
        double res = 0;
        Call(s, jit_type, "test_table_pack_unpack", res);
        EXPECT_NEAR(res, 123.0, 1e-4);
    }

    FakeluaDeleteState(s);
}

TEST(test_table, test_table_sort) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./table/test_table_sort.lua", config);
        double res = 0;
        Call(s, jit_type, "test_table_sort", res);
        EXPECT_NEAR(res, 100.0, 1e-4);
    }

    FakeluaDeleteState(s);
}

TEST(test_table, test_table_large_seq) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./table/test_table_large_seq.lua", config);
        double res = 0;
        Call(s, jit_type, "test_table_large_seq", res);
        EXPECT_NEAR(res, 8000.0, 1e-4);
    }

    FakeluaDeleteState(s);
}

TEST(test_table, test_table_seqlen) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./table/test_table_seqlen.lua", config);
        double res = 0;
        Call(s, jit_type, "test_table_seqlen", res);
        EXPECT_NEAR(res, 8100.0, 1e-4);
    }

    FakeluaDeleteState(s);
}

TEST(test_table, test_table_sort_invalid_comparator) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    CompileFile(s, "./table/test_table_sort_bad_cmp.lua", config);

    // TCC 是 C 编译器，不支持 C++ 异常传播，只测试 GCC 后端
    double res = 0;
    CallThrow(s, "test_table_sort_bad_cmp", res);

    FakeluaDeleteState(s);
}

TEST(test_table, test_table_create) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./table/test_table_create.lua", config);
        double res = 0;
        Call(s, jit_type, "test_table_create", res);
        EXPECT_NEAR(res, 100.0, 1e-4);
    }

    FakeluaDeleteState(s);
}

TEST(test_table, test_table_move) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./table/test_table_move.lua", config);
        double res = 0;
        Call(s, jit_type, "test_table_move", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_table, test_table_create_boundary) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./table/test_table_create_boundary.lua", config);
        double res = 0;
        Call(s, jit_type, "test_table_create_boundary", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_table, test_table_insert_boundary) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./table/test_table_insert_boundary.lua", config);
        double res = 0;
        Call(s, jit_type, "test_table_insert_boundary", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_table, test_table_float_index) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./table/test_table_float_index.lua", config);
        double res = 0;
        Call(s, jit_type, "test_table_float_index", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_table, test_table_remove_boundary) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./table/test_table_remove_boundary.lua", config);
        double res = 0;
        Call(s, jit_type, "test_table_remove_boundary", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_table, test_table_concat_boundary) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./table/test_table_concat_boundary.lua", config);
        double res = 0;
        Call(s, jit_type, "test_table_concat_boundary", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_table, test_table_sort_boundary) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./table/test_table_sort_boundary.lua", config);
        double res = 0;
        Call(s, jit_type, "test_table_sort_boundary", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_table, test_table_sort_custom_cmp) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./table/test_table_sort_cmp.lua", config);
        double res = 0;
        Call(s, jit_type, "test_table_sort_custom_cmp", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_table, test_table_move_overlap) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./table/test_table_sort_cmp.lua", config);
        double res = 0;
        Call(s, jit_type, "test_table_move_overlap", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_table, test_table_move_no_overlap) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./table/test_table_sort_cmp.lua", config);
        double res = 0;
        Call(s, jit_type, "test_table_move_no_overlap", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_table, test_table_concat_float) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./table/test_table_sort_cmp.lua", config);
        double res = 0;
        Call(s, jit_type, "test_table_concat_float", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_table, test_table_sort_single) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./table/test_table_sort_cmp.lua", config);
        double res = 0;
        Call(s, jit_type, "test_table_sort_single", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_table, test_table_boundary) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./table/test_table_boundary.lua", config);
        double res = 0;
        Call(s, jit_type, "test_table_boundary", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_table, test_table_boundary_error) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    CompileFile(s, "./table/test_table_boundary_error.lua", config);

    // TCC 是 C 编译器，不支持 C++ 异常传播，只测试 GCC 后端
    double res = 0;
    CallThrow(s, "test_table_boundary_error", res);

    FakeluaDeleteState(s);
}

TEST(test_table, test_table_error_paths) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    CompileFile(s, "./table/test_table_error_paths.lua", config);

    // TCC 是 C 编译器，不支持 C++ 异常传播，只测试 GCC 后端
    double res = 0;
    CallThrow(s, "test_table_insert_bad_arg", res);
    CallThrow(s, "test_table_remove_bad_arg", res);
    CallThrow(s, "test_table_sort_bad_arg", res);
    CallThrow(s, "test_table_concat_bad_arg", res);
    CallThrow(s, "test_table_concat_bad_sep", res);
    CallThrow(s, "test_table_move_bad_arg", res);
    CallThrow(s, "test_table_concat_too_many", res);
    CallThrow(s, "test_table_concat_min_max_range", res);
    CallThrow(s, "test_table_create_too_many", res);
    CallThrow(s, "test_table_insert_2pow63", res);
    CallThrow(s, "test_table_remove_2pow63", res);
    CallThrow(s, "test_table_sort_nan", res);
    CallThrow(s, "test_table_nan_key_set", res);
    CallThrow(s, "test_table_nan_key_get", res);
    CallThrow(s, "test_table_concat_nan", res);
    CallThrow(s, "test_table_concat_frac", res);

    FakeluaDeleteState(s);
}

TEST(test_table, test_table_insert_arity) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./table/test_table_insert_arity.lua", config);
        int64_t res = 0;
        Call(s, jit_type, "test_table_insert_arity", res);
        EXPECT_EQ(res, 5000LL);
    }

    FakeluaDeleteState(s);
}

TEST(test_table, test_table_move_unpack_limits) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./table/test_table_limits.lua", config);

    int64_t moved = 0;
    CallAll(s, "test_table_move_over_cap", moved);
    EXPECT_EQ(moved, 5000);

    int64_t unpacked = 0;
    CallAll(s, "test_table_unpack_ok", unpacked);
    EXPECT_EQ(unpacked, 5000);

    ExpectThrowsWith(s, "test_table_move_src_wrap", "too many elements to move");
    ExpectThrowsWith(s, "test_table_move_src_overflow", "too many elements to move");
    ExpectThrowsWith(s, "test_table_move_dst_wrap", "destination wrap around");
    ExpectThrowsWith(s, "test_table_unpack_over", "too many results to unpack", kUnpackJustOver);
    ExpectThrowsWith(s, "test_table_unpack_wrap", "too many results to unpack");

    for (const char *name: {"test_table_move_presize_skip", "test_table_move_overlap_backward", "test_table_move_empty_range"}) {
        int64_t r = 0;
        CallAll(s, name, r);
        EXPECT_EQ(r, 5000) << name;
    }

    FakeluaDeleteState(s);
}

namespace {
void RegisterOpaqueTableKeys(State *s) {
    RegisterNativeFunction(s, "opaque_table_key", 1, false, [](State *, CVar *args, int) { return args[0]; });
    RegisterNativeFunction(s, "opaque_string_key", 1, false, [](State *state, CVar *args, int) { return inter::NativeToFakeluaStringView(state, AsVar(args[0]).ToString(false, false)); });
}
}// namespace

TEST(test_table, dynamic_quick_keys_and_cross_string_representations) {
    FakeluaStateGuard state;
    RegisterOpaqueTableKeys(state.GetState());
    CompileFile(state.GetState(), "./table/test_table_dynamic_keys.lua", {});
    int64_t result = 0;
    CallAll(state.GetState(), "test_dynamic_quick_keys", result);
    EXPECT_EQ(result, 1);
}

TEST(test_table, dynamic_hash_collision_insert_update_remove) {
    FakeluaStateGuard state;
    RegisterOpaqueTableKeys(state.GetState());
    CompileFile(state.GetState(), "./table/test_table_dynamic_keys.lua", {});
    int64_t result = 0;
    CallAll(state.GetState(), "test_dynamic_collision_chains", result);
    EXPECT_EQ(result, 1);
}

TEST(test_table, host_sparse_hash_promotes_dense_prefix_without_losing_keys) {
    FakeluaStateGuard state;
    auto *s = state.GetState();
    CVar value = table::TableHelper::CreateTable(s);
    for (int64_t key: {2, 3, 4, 5, 50, 60, 70, 80, 100}) table::TableHelper::SetTableInt(s, value, key, inter::NativeToFakeluaInt(s, key * 10));
    for (int64_t key: {2, 3, 4, 5, 50, 60, 70, 80, 100}) EXPECT_EQ(inter::CVarToInteger(table::TableHelper::GetTableInt(s, value, key)), key * 10);
    EXPECT_EQ(table::TableHelper::GetTableLen(value), 0);
    table::TableHelper::SetTableInt(s, value, 1, inter::NativeToFakeluaInt(s, 10));
    EXPECT_EQ(table::TableHelper::GetTableLen(value), 5);
    EXPECT_EQ(table::TableHelper::CollectKVPairs(value).size(), 10u);
    CVar nan{};
    nan.type_ = static_cast<int>(VarType::Float);
    nan.data_.f = std::numeric_limits<double>::quiet_NaN();
    EXPECT_THROW(table::TableHelper::SetTable(s, value, nan, inter::NativeToFakeluaInt(s, 1)), std::exception);
}

TEST(test_table, host_table_and_closure_keys_use_reference_identity) {
    FakeluaStateGuard state;
    auto *s = state.GetState();
    CompileString(s, "function table_key_factory() return function() return 1 end end", {});
    CVar value = table::TableHelper::CreateTable(s);
    std::vector<CVar> keys;
    for (int i = 0; i < 12; ++i) {
        keys.push_back(table::TableHelper::CreateTable(s));
        keys.push_back(CallByNameArgs(s, JIT_INTERP, "table_key_factory", 0, nullptr));
    }
    for (size_t i = 0; i < keys.size(); ++i) table::TableHelper::SetTable(s, value, keys[i], inter::NativeToFakeluaInt(s, i + 10));
    for (size_t i = 0; i < keys.size(); ++i) EXPECT_EQ(inter::CVarToInteger(table::TableHelper::GetTable(s, value, keys[i])), i + 10);
    for (size_t i = 0; i < keys.size(); i += 3) table::TableHelper::SetTable(s, value, keys[i], inter::NativeToFakeluaNil(s));
    for (size_t i = 0; i < keys.size(); ++i) {
        const auto found = table::TableHelper::GetTable(s, value, keys[i]);
        if (i % 3 == 0) EXPECT_EQ(found.type_, static_cast<int>(VarType::Nil));
        else
            EXPECT_EQ(inter::CVarToInteger(found), i + 10);
    }
    EXPECT_EQ(table::TableHelper::CollectKVPairs(value).size(), 16u);
}

TEST(test_table, abi_spec_key_fallback_read_write_and_length) {
    FakeluaStateGuard state;
    auto *s = state.GetState();
    CVar value = table::TableHelper::CreateTable(s);
    std::array<CVar, 3> keys{inter::NativeToFakeluaDouble(s, 1.0), inter::NativeToFakeluaInt(s, 2), inter::NativeToFakeluaString(s, "label")};
    std::array<CVar, 3> values{inter::NativeToFakeluaInt(s, 10), inter::NativeToFakeluaInt(s, 20), inter::NativeToFakeluaInt(s, 30)};
    value.data_.t->spec_keys = keys.data();
    value.data_.t->spec_vals = values.data();
    value.data_.t->spec_count = keys.size();
    value.data_.t->seq_len_valid_ = 0;
    EXPECT_EQ(inter::CVarToInteger(table::TableHelper::GetTableInt(s, value, 1)), 10);
    EXPECT_EQ(inter::CVarToInteger(table::TableHelper::GetTable(s, value, keys[2])), 30);
    EXPECT_EQ(inter::CVarToInteger(table::TableHelper::GetTableStrId(s, value, "label")), 30);
    EXPECT_EQ(table::TableHelper::GetTableLen(value), 2);
    table::TableHelper::SetTableInt(s, value, 2, inter::NativeToFakeluaInt(s, 99));
    EXPECT_EQ(inter::CVarToInteger(values[1]), 99);
    EXPECT_EQ(table::TableHelper::GetTableInt(s, value, 4).type_, static_cast<int>(VarType::Nil));
    EXPECT_TRUE(table::TableHelper::VarKeyEqualInt(keys[0], 1));
    EXPECT_FALSE(table::TableHelper::VarKeyEqualInt(keys[2], 1));
}

TEST(test_table, presized_move_and_mixed_numeric_sort_contracts) {
    FakeluaStateGuard state;
    CompileFile(state.GetState(), "./table/test_table_dynamic_keys.lua", {});
    for (auto backend: AllJitTypes()) {
        int64_t result = 0;
        Call(state.GetState(), backend, "test_presized_move_and_mixed_sort", result);
        EXPECT_EQ(result, 1) << JitTypeName(backend);
    }
}

TEST(test_table, zero_initialized_abi_table_rebuilds_sequence_cache) {
    FakeluaStateGuard state;
    auto *s = state.GetState();
    // Generated C also allocates zero-initialized ABI tables without calling
    // TableHelper::CreateTable; their initial sequence cache is invalid.
    VarTable raw{};
    raw.free_list_idx_ = VarTable::INVALID_INDEX;
    CVar value{};
    value.type_ = static_cast<int>(VarType::Table);
    value.data_.t = &raw;
    table::TableHelper::SetTableInt(s, value, 1, inter::NativeToFakeluaInt(s, 10));
    table::TableHelper::SetTableInt(s, value, 2, inter::NativeToFakeluaInt(s, 20));
    EXPECT_EQ(table::TableHelper::GetTableLen(value), 2);
    EXPECT_EQ(raw.seq_len_valid_, 1u);
    table::TableHelper::SetTableInt(s, value, 1, inter::NativeToFakeluaNil(s));
    EXPECT_EQ(table::TableHelper::GetTableLen(value), 0);
    table::TableHelper::SetTableInt(s, value, 1, inter::NativeToFakeluaInt(s, 30));
    EXPECT_EQ(table::TableHelper::GetTableLen(value), 2);
}

TEST(test_table, abi_string_keys_use_bytes_across_quick_and_bucket_storage) {
    FakeluaStateGuard string_owner;
    const int64_t string_id = string_owner.GetState()->GetConstString().Alloc("ab");
    for (bool bucketed: {false, true}) {
        for (auto representation: {VarType::String, VarType::StringId}) {
            for (auto backend: AllJitTypes()) {
                SCOPED_TRACE(::testing::Message() << bucketed << " " << static_cast<int>(representation) << " " << JitTypeName(backend));
                FakeluaStateGuard state;
                VarTable raw{};
                raw.count_ = 1;
                raw.free_list_idx_ = VarTable::INVALID_INDEX;
                std::array<VarTable::TableNode, 3> nodes{};
                std::array<uint32_t, 3> active{};
                const auto hash = VarString::HashOf("ab");
                auto *entry = &raw.quick_data_[0];
                if (bucketed) {
                    raw.bucket_count_ = 2;
                    raw.nodes_ = nodes.data();
                    raw.active_list_ = active.data();
                    active[0] = hash & (raw.bucket_count_ - 1);
                    entry = &nodes[active[0]].entry;
                    for (auto &node: nodes) {
                        node.next = VarTable::INVALID_INDEX;
                        node.active_pos = VarTable::INVALID_INDEX;
                    }
                    nodes[active[0]].active_pos = 0;
                    raw.free_list_idx_ = 2;
                }
                // Host-provided ABI tables can retain their own string storage.
                // The owning State outlives every consumer and owns the bytes.
                entry->key.type_ = static_cast<int>(representation);
                if (representation == VarType::String) entry->key.data_.s = reinterpret_cast<VarString *>(string_id);
                else
                    entry->key.data_.i = string_id;
                entry->val.SetInt(42);
                entry->hash = hash;
                CVar wrapped{};
                wrapped.type_ = static_cast<int>(VarType::Table);
                wrapped.data_.t = &raw;
                EXPECT_EQ(inter::CVarToInteger(table::TableHelper::GetTableStrId(state.GetState(), wrapped, "ab")), 42);
                RegisterNativeFunction(state.GetState(), "legacy_abi_table", 0, false, [wrapped](State *, CVar *, int) { return wrapped; });
                CompileString(state.GetState(), R"(
                    function test_legacy_abi_table()
                        local value = legacy_abi_table()
                        assert(value.ab == 42)
                        assert(value.bA == nil and value.zz == nil)
                        value.ab = 99
                        assert(value.ab == 99)
                        return 1
                    end
                )",
                              {});
                int64_t result = 0;
                Call(state.GetState(), backend, "test_legacy_abi_table", result);
                EXPECT_EQ(result, 1);
                EXPECT_EQ(entry->val.GetInt(), 99);
                EXPECT_EQ(inter::CVarToInteger(table::TableHelper::GetTableStrId(state.GetState(), wrapped, "ab")), 99);
            }
        }
    }
}

TEST(test_table, sparse_prefix_hash_resize_keeps_integer_and_string_entries) {
    FakeluaStateGuard state;
    CompileFile(state.GetState(), "./table/test_table_sparse_prefix_resize.lua", {});
    int64_t result = 0;
    CallAll(state.GetState(), "test_sparse_prefix_resize", result);
    EXPECT_EQ(result, 1);
}

TEST(test_table, mixed_constructor_and_dynamic_store_contracts) {
    FakeluaStateGuard state;
    CompileFile(state.GetState(), "./table/test_table_dynamic_keys.lua", {});
    int64_t result = 0;
    CallAll(state.GetState(), "test_mixed_constructor_and_dynamic_store_contracts", result);
    EXPECT_EQ(result, 1);
}

TEST(test_table, loaded_source_comparator_and_unpack_type_contract) {
    FakeluaStateGuard state;
    CompileFile(state.GetState(), "./table/test_table_dynamic_keys.lua", {});
    int64_t result = 0;
    CallAll(state.GetState(), "test_loaded_sort_comparator", result);
    EXPECT_EQ(result, 1);
}

TEST(test_table, interp_table_fastpath_edge_cases_across_backends) {
    for (auto backend: AllJitTypes()) {
        SCOPED_TRACE(JitTypeName(backend));
        FakeluaStateGuard guard;
        State *s = guard.GetState();

        // Synthetic ABI spec table (spec_count > 0 without spec_get) + wrapped NativeObject spec table.
        VarTable abi_spec{};
        abi_spec.free_list_idx_ = VarTable::INVALID_INDEX;
        CVar tag_key{};
        tag_key.type_ = static_cast<int>(VarType::StringId);
        tag_key.data_.i = s->GetConstString().Alloc("tag");
        std::array<CVar, 2> spec_keys{inter::NativeToFakeluaInt(s, 1), tag_key};
        std::array<CVar, 2> spec_vals{inter::NativeToFakeluaInt(s, 77), inter::NativeToFakeluaInt(s, 88)};
        abi_spec.spec_keys = spec_keys.data();
        abi_spec.spec_vals = spec_vals.data();
        abi_spec.spec_count = static_cast<uint32_t>(spec_keys.size());
        CVar abi_spec_cv{};
        abi_spec_cv.type_ = static_cast<int>(VarType::Table);
        abi_spec_cv.data_.t = &abi_spec;

        RegisterNativeFunction(s, "get_abi_spec_table", 0, false, [abi_spec_cv](State *, CVar *, int) { return abi_spec_cv; });
        RegisterNativeFunction(s, "check_abi_spec", 0, false, [backend](State *st, CVar *, int) {
            return inter::NativeToFakeluaInt(st, backend == JIT_INTERP ? 1 : 0);
        });
        auto &obj_mgr = s->GetNativeObjectManager();
        const int64_t obj_gid = obj_mgr.CreateGroup();
        NativeObject *spec_obj = obj_mgr.Create(obj_gid, "fastpath_spec", 1);
        spec_obj->SetInt("x", 111);
        spec_obj->SetInt("1", 222);
        RegisterNativeFunction(s, "get_native_spec_table", 0, false, [spec_obj](State *st, CVar *, int) {
            return spec_obj->Wrap(st);
        });

        CompileConfig cfg{};
        cfg.disable_jit[JIT_TCC] = (backend != JIT_TCC);
        cfg.disable_jit[JIT_GCC] = (backend != JIT_GCC);
        cfg.disable_jit[JIT_INTERP] = (backend != JIT_INTERP);

        CompileString(s, R"(
local const_arr = { 10, 20, 30, 40, 50 }
local const_rec = { x = 7, y = 8, ab = 9 }

function test_fastpath_edges()
    -- 1. Const table reads (arr_ and quick_data_)
    assert(const_arr[1] == 10 and const_arr[5] == 50 and const_arr[6] == nil)
    assert(const_arr[0] == nil and const_arr[-1] == nil)
    assert(const_rec.x == 7 and const_rec.y == 8 and const_rec.ab == 9)
    assert(const_rec.bA == nil and const_rec.missing == nil)

    -- 2. Dense arr_ sequential append across cap growths (4 -> 8 -> 16 -> 32) + #t tracking
    local a = {}
    for i = 1, 20 do
        a[i] = i * 3
        assert(#a == i)
    end
    assert(a[1] == 3 and a[20] == 60 and a[21] == nil)
    -- In-bounds overwrite keeps #a intact
    a[5] = 500
    assert(a[5] == 500 and #a == 20)
    -- Writing nil at arr_size_ + 1 must not grow arr_size_ or change #a
    a[21] = nil
    assert(#a == 20 and a[21] == nil)
    -- Nil deletion inside arr_ shrinks #a; appending at arr_size_ + 1 must not advance #a past hole
    a[10] = nil
    assert(a[10] == nil and #a == 9)
    a[21] = 63
    assert(a[21] == 63 and #a == 9)
    -- Refilling hole restores full #a
    a[10] = 30
    assert(a[10] == 30 and #a == 21)

    -- 3. Float keys aliasing int keys (1.0, 2.0, -0.0) + non-integer float keys (1.5)
    local f = { 100, 200 }
    assert(f[1.0] == 100 and f[2.0] == 200)
    f[1.0] = 101
    assert(f[1] == 101 and f[1.0] == 101)
    f[-0.0] = 55
    assert(f[0] == 55 and f[-0.0] == 55)
    f[1.5] = 15
    assert(f[1.5] == 15 and f[1] == 101)

    -- 4. Negative / zero / OOB / extreme int keys in quick_data_
    local q = {}
    assert(q[0] == nil and q[-1] == nil and q[100] == nil)
    q[0] = 11
    q[-1] = 22
    q[1000] = 33
    q[math.mininteger] = 44
    q[math.maxinteger] = 55
    assert(q[0] == 11 and q[-1] == 22 and q[1000] == 33)
    assert(q[math.mininteger] == 44 and q[math.maxinteger] == 55)
    assert(q[1] == nil and q[-2] == nil)
    q[-1] = nil
    assert(q[-1] == nil and q[0] == 11)

    -- 5. quick_data_ StringId hits, misses, djb2 collisions ("ab" vs "bA"), dynamic String aliasing, and 8 -> 9 rehash
    local s = {}
    assert(s.ab == nil and s.bA == nil)
    s.ab = 1
    assert(s.ab == 1 and s.bA == nil and s.zz == nil)
    s.bA = 2
    assert(s.ab == 1 and s.bA == 2 and s.zz == nil)
    s.ab = 10
    assert(s.ab == 10 and s.bA == 2)
    s.ab = nil
    assert(s.ab == nil and s.bA == 2)

    local dyn = {}
    local kdyn = "he" .. "llo"
    dyn[kdyn] = 123
    assert(dyn.hello == 123)
    dyn.hello = 456
    assert(dyn[kdyn] == 456 and dyn.hello == 456)
    local cnt = 0
    for _, _ in pairs(dyn) do cnt = cnt + 1 end
    assert(cnt == 1)
    dyn[kdyn] = 789
    assert(dyn.hello == 789)

    local grow = {}
    grow.k1 = 1
    grow.k2 = 2
    grow.k3 = 3
    grow.k4 = 4
    grow.k5 = 5
    grow.k6 = 6
    grow.k7 = 7
    grow.k8 = 8
    grow.k9 = 9
    grow.k10 = 10
    assert(grow.k1 == 1 and grow.k8 == 8 and grow.k9 == 9 and grow.k10 == 10 and grow.k11 == nil)
    grow.k5 = 55
    assert(grow.k5 == 55)

    -- 6. Self-aliasing GETTABLE (cur = cur.a, idx = map[idx])
    local n3 = { v = 99 }
    local n2 = { a = n3 }
    local n1 = { a = n2 }
    local cur = n1
    while cur.a do cur = cur.a end
    assert(cur.v == 99)
    local map = { 2, 3, 4, 1 }
    local idx = 1
    idx = map[idx]
    idx = map[idx]
    assert(idx == 3)

    -- 7. Boxed locals (exercises InterpreterExecuteT<true>)
    local boxed_t = { 5, 6, 7, p = 10 }
    local boxed_k = 2
    local function bump()
        boxed_t[boxed_k] = boxed_t[boxed_k] + 1
        boxed_t.p = boxed_t.p + boxed_t[1]
        boxed_t.q = 42
        return boxed_t[boxed_k] + boxed_t.p + boxed_t.q
    end
    assert(bump() == (7 + 15 + 42))

    -- 8. ABI spec table read (spec_count > 0) and NativeObject spec table (spec_get/spec_set != nil, spec_count == 0)
    if check_abi_spec() ~= 0 then
        local sp = get_abi_spec_table()
        assert(sp[1] == 77 and sp.tag == 88 and sp.none == nil)
    end
    local nsp = get_native_spec_table()
    assert(nsp.x == 111 and nsp.missing == nil)
    nsp.x = 333
    nsp.y = 444
    assert(nsp.x == 333 and nsp.y == 444)

    return 1
end
)",
                      cfg);

        int64_t result = 0;
        Call(s, backend, "test_fastpath_edges", result);
        EXPECT_EQ(result, 1);
        EXPECT_EQ(spec_obj->GetInt("x"), 333);
        EXPECT_EQ(spec_obj->GetInt("y"), 444);
        obj_mgr.DestroyGroup(obj_gid);
    }
}

TEST(test_table, interp_table_error_location_and_stack_across_backends) {
    for (auto backend: AllJitTypes()) {
        SCOPED_TRACE(JitTypeName(backend));
        FakeluaStateGuard guard;
        State *s = guard.GetState();

        CompileConfig cfg{};
        cfg.debug_mode = false;
        cfg.disable_jit[JIT_TCC] = (backend != JIT_TCC);
        cfg.disable_jit[JIT_GCC] = (backend != JIT_GCC);
        cfg.disable_jit[JIT_INTERP] = (backend != JIT_INTERP);

        CompileString(s, R"(
local const_arr = { 10, 20 }
local const_rec = { x = 1 }

function inner_get_nontable(x)
    return x[1]
end

function inner_set_nontable(x)
    x[1] = 2
    return 0
end

function inner_get_nilkey()
    local t = { 1, 2 }
    local k = nil
    return t[k]
end

function inner_set_nilkey()
    local t = { 1, 2 }
    local k = nil
    t[k] = 3
    return 0
end

function inner_get_nankey()
    local t = { 1, 2 }
    local k = 0.0 / 0.0
    return t[k]
end

function inner_set_nankey()
    local t = { 1, 2 }
    local k = 0.0 / 0.0
    t[k] = 3
    return 0
end

function inner_const_arr_overwrite()
    const_arr[1] = 99
    return 0
end

function inner_const_arr_append()
    const_arr[3] = 30
    return 0
end

function inner_const_rec_update()
    const_rec.x = 2
    return 0
end

function inner_const_rec_insert()
    const_rec.y = 2
    return 0
end
)",
                      cfg);

        CompileString(s, R"(
function outer_get_nontable(x) local v = inner_get_nontable(x) return v + 1 end
function outer_set_nontable(x) local v = inner_set_nontable(x) return v + 1 end
function outer_get_nilkey() local v = inner_get_nilkey() return v + 1 end
function outer_set_nilkey() local v = inner_set_nilkey() return v + 1 end
function outer_get_nankey() local v = inner_get_nankey() return v + 1 end
function outer_set_nankey() local v = inner_set_nankey() return v + 1 end
function outer_const_arr_overwrite() local v = inner_const_arr_overwrite() return v + 1 end
function outer_const_arr_append() local v = inner_const_arr_append() return v + 1 end
function outer_const_rec_update() local v = inner_const_rec_update() return v + 1 end
function outer_const_rec_insert() local v = inner_const_rec_insert() return v + 1 end
)",
                      cfg);

        struct ErrorCase {
            const char *outer_fn;
            const char *inner_fn;
            const char *expected_msg;
            int expected_interp_line;
            bool pass_int_arg;
        };
        const ErrorCase cases[] = {
                {"outer_get_nontable", "inner_get_nontable", "attempt to index a non-table value", 6, true},
                {"outer_set_nontable", "inner_set_nontable", "attempt to index a non-table value", 10, true},
                {"outer_get_nilkey", "inner_get_nilkey", "table index is nil", 17, false},
                {"outer_set_nilkey", "inner_set_nilkey", "table index is nil", 23, false},
                {"outer_get_nankey", "inner_get_nankey", "table index is NaN", 30, false},
                {"outer_set_nankey", "inner_set_nankey", "table index is NaN", 36, false},
                {"outer_const_arr_overwrite", "inner_const_arr_overwrite", "attempt to modify a const table", 41, false},
                {"outer_const_arr_append", "inner_const_arr_append", "attempt to modify a const table", 46, false},
                {"outer_const_rec_update", "inner_const_rec_update", "attempt to modify a const table", 51, false},
                {"outer_const_rec_insert", "inner_const_rec_insert", "attempt to modify a const table", 56, false},
        };

        for (const auto &c: cases) {
            SCOPED_TRACE(c.outer_fn);
            int64_t ret = 0;
            try {
                if (c.pass_int_arg) {
                    Call(s, backend, c.outer_fn, ret, int64_t{42});
                } else {
                    Call(s, backend, c.outer_fn, ret);
                }
                FAIL() << "Expected exception for " << c.outer_fn;
            } catch (const FakeluaException &e) {
                EXPECT_NE(e.Msg().find(c.expected_msg), std::string::npos) << "msg=" << e.Msg();
                EXPECT_TRUE(e.HasLoc()) << e.what();
                if (backend == JIT_INTERP) {
                    const std::string line_suffix = ":" + std::to_string(c.expected_interp_line);
                    EXPECT_NE(e.Loc().find(line_suffix), std::string::npos) << "loc=" << e.Loc();
                }
                EXPECT_NE(e.LuaStack().find(c.inner_fn), std::string::npos) << "stack=\n" << e.LuaStack();
                EXPECT_NE(e.LuaStack().find(c.outer_fn), std::string::npos) << "stack=\n" << e.LuaStack();
            }
        }
    }
}

TEST(test_table, sort_rejects_comparator_that_orders_element_before_itself) {
    FakeluaStateGuard state;
    CompileString(state.GetState(), R"LUA(
        package "main"
        function test_sort_reflexive_comparator()
            local t = {3, 1, 2}
            local ok_always = pcall(function() table.sort(t, function(a, b) return true end) end)
            if ok_always then return -1 end
            local loaded_true = load("return true")
            local ok_loaded = pcall(function() table.sort({2, 1}, loaded_true) end)
            if ok_loaded then return -2 end
            local ok_cycle = pcall(function()
                table.sort({1, 2, 3, 4}, function(a, b) return (a + b) % 2 == 1 or a < b end)
            end)
            local sorted = {5, 3, 4, 1, 2}
            table.sort(sorted, loaded_true == nil and nil or function(a, b) return a < b end)
            if sorted[1] ~= 1 or sorted[5] ~= 5 then return -3 end
            return 1
        end
    )LUA",
                  {});
    int64_t result = 0;
    CallAll(state.GetState(), "test_sort_reflexive_comparator", result);
    EXPECT_EQ(result, 1);
}
