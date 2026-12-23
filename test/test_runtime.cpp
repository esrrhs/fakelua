#include "compile/compiler.h"
#include "fakelua.h"
#include "interp/func_proto.h"
#include "interp/runtime.h"
#include "interp/vm_ops.h"
#include "jit/vm.h"
#include "native/runtime/native_runtime.h"
#include "native/table/native_table.h"
#include "interp/opcode.h"
#include "state/const_string.h"
#include "state/heap.h"
#include "state/state.h"
#include "util/file_util.h"
#include "util/os.h"
#include "var/var.h"
#include "var/var_multi.h"
#include "var/var_string.h"
#include "var/var_table.h"
#include "var/var_type.h"
#include "gtest/gtest.h"
#include <cmath>
#include <cstring>
#include <filesystem>
#include <limits>
#include <utility>
#include <vector>

using namespace fakelua;

namespace {

constexpr int kInvalidVarInterfaceType = 999;

[[nodiscard]] int InvalidVarInterfaceTypeValue() {
    volatile int value = kInvalidVarInterfaceType;
    return value;
}

struct InvalidVarImpl final : public VarInterface {
    [[nodiscard]] Type ViGetType() const override {
        // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange)
        return static_cast<Type>(InvalidVarInterfaceTypeValue());
    }

    void ViSetNil() override {
    }

    void ViSetBool(bool) override {
    }

    void ViSetInt(int64_t) override {
    }

    void ViSetFloat(double) override {
    }

    void ViSetString(const std::string_view &) override {
    }

    void ViSetTable(const std::vector<std::pair<VarInterface *, VarInterface *>> &) override {
    }

    [[nodiscard]] bool ViGetBool() const override {
        return false;
    }

    [[nodiscard]] int64_t ViGetInt() const override {
        return 0;
    }

    [[nodiscard]] double ViGetFloat() const override {
        return 0;
    }

    [[nodiscard]] std::string_view ViGetString() const override {
        return {};
    }

    [[nodiscard]] size_t ViGetTableSize() const override {
        return 0;
    }

    [[nodiscard]] std::pair<VarInterface *, VarInterface *> ViGetTableKv(int) const override {
        return {};
    }

    [[nodiscard]] std::string ViToString(int) const override {
        return "invalid";
    }
};

}// namespace

static CVar VmFn0(VarClosure *_CL) {
    Var ret;
    ret.SetInt(123);
    return ret;
}

static CVar VmFnEcho1(VarClosure *_CL, CVar a1) {
    return a1;
}

static CVar VmFnEcho2(VarClosure *_CL, CVar a1, CVar a2) {
    return a1;
}

static CVar VmFnEcho3(VarClosure *_CL, CVar a1, CVar a2, CVar a3) {
    return a1;
}

static CVar VmFnEcho4(VarClosure *_CL, CVar a1, CVar a2, CVar a3, CVar a4) {
    return a1;
}

static CVar VmFnEcho5(VarClosure *_CL, CVar a1, CVar a2, CVar a3, CVar a4, CVar a5) {
    return a1;
}

static CVar VmFnEcho6(VarClosure *_CL, CVar a1, CVar a2, CVar a3, CVar a4, CVar a5, CVar a6) {
    return a1;
}

static CVar VmFnEcho7(VarClosure *_CL, CVar a1, CVar a2, CVar a3, CVar a4, CVar a5, CVar a6, CVar a7) {
    return a1;
}

static CVar VmFnEcho8(VarClosure *_CL, CVar a1, CVar a2, CVar a3, CVar a4, CVar a5, CVar a6, CVar a7, CVar a8) {
    return a1;
}

#define TEST_JIT_TYPE JIT_TCC

static CVar callVmWithNArgs(State *s, const char *name, int n) {
    CVar args[9];
    for (int i = 0; i < 9; ++i) {
        args[i] = inter::NativeToFakeluaInt(s, 100 + i);
    }

    switch (n) {
        case 1:
            return FakeluaCallByName(s, TEST_JIT_TYPE, name, 1, args[0]);
        case 2:
            return FakeluaCallByName(s, TEST_JIT_TYPE, name, 2, args[0], args[1]);
        case 3:
            return FakeluaCallByName(s, TEST_JIT_TYPE, name, 3, args[0], args[1], args[2]);
        case 4:
            return FakeluaCallByName(s, TEST_JIT_TYPE, name, 4, args[0], args[1], args[2], args[3]);
        case 5:
            return FakeluaCallByName(s, TEST_JIT_TYPE, name, 5, args[0], args[1], args[2], args[3], args[4]);
        case 6:
            return FakeluaCallByName(s, TEST_JIT_TYPE, name, 6, args[0], args[1], args[2], args[3], args[4], args[5]);
        case 7:
            return FakeluaCallByName(s, TEST_JIT_TYPE, name, 7, args[0], args[1], args[2], args[3], args[4], args[5], args[6]);
        case 8:
            return FakeluaCallByName(s, TEST_JIT_TYPE, name, 8, args[0], args[1], args[2], args[3], args[4], args[5], args[6], args[7]);
        default:
            break;
    }
    return {};
}

TEST(runtime, exec_returns_output) {
    const std::string out = Exec("echo fakelua_runtime_test");
    ASSERT_NE(out.find("fakelua_runtime_test"), std::string::npos);
}

TEST(runtime, vm_call_by_name_success_cases) {
    State s;
    s.GetVM().RegisterFunction(VmFunction("fn0", 0, TEST_JIT_TYPE, reinterpret_cast<void *>(&VmFn0), {}));
    // 为每个 arity 注册一个匹配 arg_count 的函数（Bug M：FakeluaCallByName 严格校验）。
    s.GetVM().RegisterFunction(VmFunction("fnv1", 1, TEST_JIT_TYPE, reinterpret_cast<void *>(&VmFnEcho1), {}));
    s.GetVM().RegisterFunction(VmFunction("fnv2", 2, TEST_JIT_TYPE, reinterpret_cast<void *>(&VmFnEcho2), {}));
    s.GetVM().RegisterFunction(VmFunction("fnv3", 3, TEST_JIT_TYPE, reinterpret_cast<void *>(&VmFnEcho3), {}));
    s.GetVM().RegisterFunction(VmFunction("fnv4", 4, TEST_JIT_TYPE, reinterpret_cast<void *>(&VmFnEcho4), {}));
    s.GetVM().RegisterFunction(VmFunction("fnv5", 5, TEST_JIT_TYPE, reinterpret_cast<void *>(&VmFnEcho5), {}));
    s.GetVM().RegisterFunction(VmFunction("fnv6", 6, TEST_JIT_TYPE, reinterpret_cast<void *>(&VmFnEcho6), {}));
    s.GetVM().RegisterFunction(VmFunction("fnv7", 7, TEST_JIT_TYPE, reinterpret_cast<void *>(&VmFnEcho7), {}));
    s.GetVM().RegisterFunction(VmFunction("fnv8", 8, TEST_JIT_TYPE, reinterpret_cast<void *>(&VmFnEcho8), {}));

    const CVar r0 = FakeluaCallByName(&s, TEST_JIT_TYPE, "fn0", 0);
    ASSERT_EQ(inter::FakeluaToNativeInt(&s, r0), 123);

    const char *names[] = {"fnv1", "fnv2", "fnv3", "fnv4", "fnv5", "fnv6", "fnv7", "fnv8"};
    for (int n = 1; n <= 8; ++n) {
        const CVar ret = callVmWithNArgs(&s, names[n - 1], n);
        ASSERT_EQ(inter::FakeluaToNativeInt(&s, ret), 100);
    }
}

TEST(runtime, vm_call_by_name_error_cases) {
    State s;
    CVar a0 = inter::NativeToFakeluaInt(&s, 0);
    CVar a1 = inter::NativeToFakeluaInt(&s, 1);
    CVar a2 = inter::NativeToFakeluaInt(&s, 2);
    CVar a3 = inter::NativeToFakeluaInt(&s, 3);
    CVar a4 = inter::NativeToFakeluaInt(&s, 4);
    CVar a5 = inter::NativeToFakeluaInt(&s, 5);
    CVar a6 = inter::NativeToFakeluaInt(&s, 6);
    CVar a7 = inter::NativeToFakeluaInt(&s, 7);
    CVar a8 = inter::NativeToFakeluaInt(&s, 8);

    EXPECT_THROW((void) FakeluaCallByName(&s, TEST_JIT_TYPE, "missing", 0), std::exception);

    s.GetVM().RegisterFunction(VmFunction("nulladdr", 0, TEST_JIT_TYPE, nullptr, {}));
    EXPECT_THROW((void) FakeluaCallByName(&s, TEST_JIT_TYPE, "nulladdr", 0), std::exception);

    s.GetVM().RegisterFunction(VmFunction("fnv", 8, TEST_JIT_TYPE, reinterpret_cast<void *>(&VmFnEcho8), {}));
    EXPECT_THROW((void) FakeluaCallByName(&s, TEST_JIT_TYPE, "fnv", 9, a0, a1, a2, a3, a4, a5, a6, a7, a8), std::exception);

    // Bug M: 参数个数与函数签名不匹配时必须抛异常（否则会读取未初始化栈内存）。
    // 这里 fnv 要求 8 个参数，分别传 3 个 / 0 个都应抛异常。
    EXPECT_THROW((void) FakeluaCallByName(&s, TEST_JIT_TYPE, "fnv", 3, a0, a1, a2), std::exception);
    EXPECT_THROW((void) FakeluaCallByName(&s, TEST_JIT_TYPE, "fnv", 0), std::exception);
}

TEST(runtime, vm_helper_functions_throw_and_alloc) {
    State s;
    EXPECT_THROW(FakeluaThrowError(&s, "runtime_error"), std::exception);
    ASSERT_NE(FakeluaAlloc(&s, 32, false), nullptr);
}

TEST(runtime, heap_allocator_boundary_and_reset) {
    HeapAllocator alloc;
    ASSERT_NE(alloc.Alloc(1024 * 1024 - 64), nullptr);
    ASSERT_NE(alloc.Alloc(128), nullptr);
    ASSERT_GT(alloc.Size(), 1024U * 1024U);

    alloc.Reset();
    ASSERT_EQ(alloc.Size(), 0U);

    EXPECT_THROW((void) alloc.Alloc(1024 * 1024 + 1), std::exception);
}

// Bug H 回归测试：当当前块已经被 padding 偏移时，一个仅略小于块大小的分配
// 不应被错误地拒绝（旧代码用 size + padding > BLOCK_SIZE 过于保守）。
TEST(runtime, heap_allocator_large_alloc_after_small) {
    HeapAllocator alloc;
    constexpr size_t kOneMiB = 1024ULL * 1024ULL;
    // 先分配一个小的非对齐大小，使 current_block_offset_ 不是 alignment 的整数倍。
    ASSERT_NE(alloc.Alloc(5), nullptr);
    // 随后分配接近块大小的内存。旧代码会拒绝（因为 BLOCK_SIZE + padding > BLOCK_SIZE），
    // 修复后应该成功切到新块。
    ASSERT_NE(alloc.Alloc(kOneMiB), nullptr);
}

TEST(runtime, generate_tmp_filename_creates_dir) {
    const auto tmpdir = std::filesystem::temp_directory_path() / "fakelua";
    std::error_code ec;
    std::filesystem::remove_all(tmpdir, ec);

    const std::string filename = GenerateTmpFilename("runtime_cov_", ".tmp");
    ASSERT_TRUE(std::filesystem::exists(tmpdir));
    ASSERT_NE(filename.find("runtime_cov_"), std::string::npos);
    ASSERT_TRUE(filename.ends_with(".tmp"));
}

TEST(runtime, inter_native_scalar_roundtrip) {
    State s;

    ASSERT_TRUE(inter::FakeluaToNativeBool(&s, inter::NativeToFakeluaBool(&s, true)));
    ASSERT_EQ(inter::FakeluaToNativeChar(&s, inter::NativeToFakeluaChar(&s, -12)), -12);
    ASSERT_EQ(inter::FakeluaToNativeUchar(&s, inter::NativeToFakeluaUchar(&s, 250)), 250);
    ASSERT_EQ(inter::FakeluaToNativeShort(&s, inter::NativeToFakeluaShort(&s, -1234)), -1234);
    ASSERT_EQ(inter::FakeluaToNativeUshort(&s, inter::NativeToFakeluaUshort(&s, 54321)), 54321);
    ASSERT_EQ(inter::FakeluaToNativeInt(&s, inter::NativeToFakeluaInt(&s, -1234567)), -1234567);
    ASSERT_EQ(inter::FakeluaToNativeUint(&s, inter::NativeToFakeluaUint(&s, 3456789012u)), 3456789012u);
    ASSERT_EQ(inter::FakeluaToNativeLong(&s, inter::NativeToFakeluaLong(&s, -99887766L)), -99887766L);
    ASSERT_EQ(inter::FakeluaToNativeUlong(&s, inter::NativeToFakeluaUlong(&s, 99887766UL)), 99887766UL);
    ASSERT_EQ(inter::FakeluaToNativeLonglong(&s, inter::NativeToFakeluaLonglong(&s, -1234567890123LL)), -1234567890123LL);
    ASSERT_EQ(inter::FakeluaToNativeUlonglong(&s, inter::NativeToFakeluaUlonglong(&s, 1234567890123ULL)), 1234567890123ULL);
    ASSERT_FLOAT_EQ(inter::FakeluaToNativeFloat(&s, inter::NativeToFakeluaFloat(&s, 1.25f)), 1.25f);
    ASSERT_DOUBLE_EQ(inter::FakeluaToNativeDouble(&s, inter::NativeToFakeluaDouble(&s, 2.75)), 2.75);
    ASSERT_FLOAT_EQ(inter::FakeluaToNativeFloat(&s, inter::NativeToFakeluaInt(&s, 9)), 9.0f);
    ASSERT_DOUBLE_EQ(inter::FakeluaToNativeDouble(&s, inter::NativeToFakeluaInt(&s, 11)), 11.0);

    char mutable_str[] = "mutable";
    ASSERT_EQ(inter::FakeluaToNativeString(&s, inter::NativeToFakeluaCstr(&s, "hello")), "hello");
    ASSERT_EQ(inter::FakeluaToNativeString(&s, inter::NativeToFakeluaStr(&s, mutable_str)), "mutable");
    ASSERT_EQ(inter::FakeluaToNativeString(&s, inter::NativeToFakeluaString(&s, std::string("world"))), "world");
    const std::string sv = "view";
    ASSERT_EQ(inter::FakeluaToNativeStringView(&s, inter::NativeToFakeluaStringView(&s, std::string_view(sv))), "view");
}

// 验证 StateConfig 中 TCC include_paths 能被正确传递到 State
TEST(runtime, state_config_is_stored) {
    StateConfig cfg;
    cfg.tcc_config.include_paths = {"/tmp/custom_include"};
    cfg.gcc_config.libraries = {"customlib"};
    FakeluaStateGuard sg(cfg);
    auto s = sg.GetState();

    ASSERT_EQ(s->GetStateConfig().tcc_config.include_paths.size(), 1u);
    ASSERT_EQ(s->GetStateConfig().tcc_config.include_paths[0], "/tmp/custom_include");
    ASSERT_EQ(s->GetStateConfig().gcc_config.libraries.size(), 1u);
    ASSERT_EQ(s->GetStateConfig().gcc_config.libraries[0], "customlib");
}

// ==========================================
// 合并自 test_vm_cvar_call.cpp 的测试用例与辅助定义
// ==========================================

// 定义 9 到 32 个参数的辅助参数类型宏
#define PARAMS_9 CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar, CVar
#define PARAMS_10 PARAMS_9, CVar
#define PARAMS_11 PARAMS_10, CVar
#define PARAMS_12 PARAMS_11, CVar
#define PARAMS_13 PARAMS_12, CVar
#define PARAMS_14 PARAMS_13, CVar
#define PARAMS_15 PARAMS_14, CVar
#define PARAMS_16 PARAMS_15, CVar
#define PARAMS_17 PARAMS_16, CVar
#define PARAMS_18 PARAMS_17, CVar
#define PARAMS_19 PARAMS_18, CVar
#define PARAMS_20 PARAMS_19, CVar
#define PARAMS_21 PARAMS_20, CVar
#define PARAMS_22 PARAMS_21, CVar
#define PARAMS_23 PARAMS_22, CVar
#define PARAMS_24 PARAMS_23, CVar
#define PARAMS_25 PARAMS_24, CVar
#define PARAMS_26 PARAMS_25, CVar
#define PARAMS_27 PARAMS_26, CVar
#define PARAMS_28 PARAMS_27, CVar
#define PARAMS_29 PARAMS_28, CVar
#define PARAMS_30 PARAMS_29, CVar
#define PARAMS_31 PARAMS_30, CVar
#define PARAMS_32 PARAMS_31, CVar

// 使用宏定义 VmFnEcho9 到 VmFnEcho32
#define DEFINE_ECHO_FN(N)                                                                                                                                                                              \
    static CVar VmFnEcho##N(VarClosure *_CL, PARAMS_##N) {                                                                                                                                             \
        CVar ret;                                                                                                                                                                                      \
        ret.type_ = static_cast<int>(VarType::Int);                                                                                                                                                    \
        ret.data_.i = N;                                                                                                                                                                               \
        return ret;                                                                                                                                                                                    \
    }

DEFINE_ECHO_FN(9)
DEFINE_ECHO_FN(10)
DEFINE_ECHO_FN(11)
DEFINE_ECHO_FN(12)
DEFINE_ECHO_FN(13)
DEFINE_ECHO_FN(14)
DEFINE_ECHO_FN(15)
DEFINE_ECHO_FN(16)
DEFINE_ECHO_FN(17)
DEFINE_ECHO_FN(18)
DEFINE_ECHO_FN(19)
DEFINE_ECHO_FN(20)
DEFINE_ECHO_FN(21)
DEFINE_ECHO_FN(22)
DEFINE_ECHO_FN(23)
DEFINE_ECHO_FN(24)
DEFINE_ECHO_FN(25)
DEFINE_ECHO_FN(26)
DEFINE_ECHO_FN(27)
DEFINE_ECHO_FN(28)
DEFINE_ECHO_FN(29)
DEFINE_ECHO_FN(30)
DEFINE_ECHO_FN(31)
DEFINE_ECHO_FN(32)

#undef DEFINE_ECHO_FN

// 模拟空实现的 C++ 函数，用于异常测试
static CVar VmFnDummy() {
    return CVar{};
}

TEST(vm_cvar_call, arity_9_to_32) {
    State s;
    CVar a;
    a.type_ = static_cast<int>(VarType::Int);
    a.data_.i = 999;

#define ARG_LIST_9 a, a, a, a, a, a, a, a, a
#define ARG_LIST_10 ARG_LIST_9, a
#define ARG_LIST_11 ARG_LIST_10, a
#define ARG_LIST_12 ARG_LIST_11, a
#define ARG_LIST_13 ARG_LIST_12, a
#define ARG_LIST_14 ARG_LIST_13, a
#define ARG_LIST_15 ARG_LIST_14, a
#define ARG_LIST_16 ARG_LIST_15, a
#define ARG_LIST_17 ARG_LIST_16, a
#define ARG_LIST_18 ARG_LIST_17, a
#define ARG_LIST_19 ARG_LIST_18, a
#define ARG_LIST_20 ARG_LIST_19, a
#define ARG_LIST_21 ARG_LIST_20, a
#define ARG_LIST_22 ARG_LIST_21, a
#define ARG_LIST_23 ARG_LIST_22, a
#define ARG_LIST_24 ARG_LIST_23, a
#define ARG_LIST_25 ARG_LIST_24, a
#define ARG_LIST_26 ARG_LIST_25, a
#define ARG_LIST_27 ARG_LIST_26, a
#define ARG_LIST_28 ARG_LIST_27, a
#define ARG_LIST_29 ARG_LIST_28, a
#define ARG_LIST_30 ARG_LIST_29, a
#define ARG_LIST_31 ARG_LIST_30, a
#define ARG_LIST_32 ARG_LIST_31, a

#define TEST_VM_CALL(N)                                                                                                                                                                                \
    s.GetVM().RegisterFunction(VmFunction("fnv" #N, N, TEST_JIT_TYPE, reinterpret_cast<void *>(&VmFnEcho##N), {}));                                                                                    \
    {                                                                                                                                                                                                  \
        CVar ret = FakeluaCallByName(&s, TEST_JIT_TYPE, "fnv" #N, N, ARG_LIST_##N);                                                                                                                    \
        ASSERT_EQ(ret.type_, static_cast<int>(VarType::Int));                                                                                                                                          \
        ASSERT_EQ(ret.data_.i, N);                                                                                                                                                                     \
    }

    TEST_VM_CALL(9)
    TEST_VM_CALL(10)
    TEST_VM_CALL(11)
    TEST_VM_CALL(12)
    TEST_VM_CALL(13)
    TEST_VM_CALL(14)
    TEST_VM_CALL(15)
    TEST_VM_CALL(16)
    TEST_VM_CALL(17)
    TEST_VM_CALL(18)
    TEST_VM_CALL(19)
    TEST_VM_CALL(20)
    TEST_VM_CALL(21)
    TEST_VM_CALL(22)
    TEST_VM_CALL(23)
    TEST_VM_CALL(24)
    TEST_VM_CALL(25)
    TEST_VM_CALL(26)
    TEST_VM_CALL(27)
    TEST_VM_CALL(28)
    TEST_VM_CALL(29)
    TEST_VM_CALL(30)
    TEST_VM_CALL(31)
    TEST_VM_CALL(32)

#undef TEST_VM_CALL
#undef ARG_LIST_32
#undef ARG_LIST_31
#undef ARG_LIST_30
#undef ARG_LIST_29
#undef ARG_LIST_28
#undef ARG_LIST_27
#undef ARG_LIST_26
#undef ARG_LIST_25
#undef ARG_LIST_24
#undef ARG_LIST_23
#undef ARG_LIST_22
#undef ARG_LIST_21
#undef ARG_LIST_20
#undef ARG_LIST_19
#undef ARG_LIST_18
#undef ARG_LIST_17
#undef ARG_LIST_16
#undef ARG_LIST_15
#undef ARG_LIST_14
#undef ARG_LIST_13
#undef ARG_LIST_12
#undef ARG_LIST_11
#undef ARG_LIST_10
#undef ARG_LIST_9
}

TEST(vm_cvar_call, parameter_limit_exceptions) {
    State s;

    // 1. 测试 expected_arg_count > kMaxFunctionInputParams (32)
    s.GetVM().RegisterFunction(VmFunction("fn_too_many", 33, TEST_JIT_TYPE, reinterpret_cast<void *>(&VmFnDummy), {}));
    EXPECT_THROW(FakeluaCallByName(&s, TEST_JIT_TYPE, "fn_too_many", 0), std::exception);

    // 2. 测试 arg_num > kMaxFunctionInputParams (32)
    s.GetVM().RegisterFunction(VmFunction("fn_ok", 2, TEST_JIT_TYPE, reinterpret_cast<void *>(&VmFnDummy), {}));
    EXPECT_THROW(FakeluaCallByName(&s, TEST_JIT_TYPE, "fn_ok", 33), std::exception);
}

// 供多返回值测试使用的 C++ 辅助函数
static CVar VmFnEchoArg4(VarClosure *_CL, CVar a1, CVar a2, CVar a3, CVar a4) {
    return a4;
}

static CVar VmFnEchoArg2(VarClosure *_CL, CVar a1, CVar a2) {
    return a2;
}

static CVar VmFnEchoArg3(VarClosure *_CL, CVar a1, CVar a2, CVar a3) {
    return a3;
}

TEST(vm_cvar_call, multi_return_expansion) {
    State s;

    // 注册测试函数
    s.GetVM().RegisterFunction(VmFunction("echo4", 4, TEST_JIT_TYPE, reinterpret_cast<void *>(&VmFnEchoArg4), {}));
    s.GetVM().RegisterFunction(VmFunction("echo2", 2, TEST_JIT_TYPE, reinterpret_cast<void *>(&VmFnEchoArg2), {}));
    s.GetVM().RegisterFunction(VmFunction("echo3", 3, TEST_JIT_TYPE, reinterpret_cast<void *>(&VmFnEchoArg3), {}));

    // 构造 CVar 常规参数
    CVar int1 = inter::NativeToFakeluaInt(&s, 1);
    CVar int20 = inter::NativeToFakeluaInt(&s, 20);
    CVar int30 = inter::NativeToFakeluaInt(&s, 30);
    CVar int40 = inter::NativeToFakeluaInt(&s, 40);
    CVar int50 = inter::NativeToFakeluaInt(&s, 50);
    CVar int100 = inter::NativeToFakeluaInt(&s, 100);

    // 构造含有 2 个元素的 Multi 参数
    VarMulti *m_two_a = VarMulti::AllocTemp(&s, 2);
    m_two_a->GetVars()[0] = int20;
    m_two_a->GetVars()[1] = int30;

    CVar multi_two_a;
    multi_two_a.type_ = static_cast<int>(VarType::Multi);
    multi_two_a.data_.m = m_two_a;

    // 构造另一个含有 2 个元素的 Multi 参数
    VarMulti *m_two_b = VarMulti::AllocTemp(&s, 2);
    m_two_b->GetVars()[0] = int40;
    m_two_b->GetVars()[1] = int50;

    CVar multi_two_b;
    multi_two_b.type_ = static_cast<int>(VarType::Multi);
    multi_two_b.data_.m = m_two_b;

    // 构造空 Multi 参数
    VarMulti *m_empty = VarMulti::AllocTemp(&s, 0);
    CVar multi_empty;
    multi_empty.type_ = static_cast<int>(VarType::Multi);
    multi_empty.data_.m = m_empty;

    // 构造 1 个元素的 Multi 参数
    VarMulti *m_one = VarMulti::AllocTemp(&s, 1);
    m_one->GetVars()[0] = int20;
    CVar multi_one;
    multi_one.type_ = static_cast<int>(VarType::Multi);
    multi_one.data_.m = m_one;

    // 1. 分支 A: has_any_multi 为 true，但最后一个参数不是 Multi 并且 arg_num != expected_arg_count -> 抛出异常
    EXPECT_THROW(FakeluaCallByName(&s, TEST_JIT_TYPE, "echo2", 3, multi_two_a, int1, int20), std::exception);

    // 2. 正常的多参数解包覆盖：
    // expected_arg_count = 4, 我们传 3 个参数：int1, multi_two_a (非末尾，只取 vars[0]), multi_two_b (末尾，全部展开)
    // 预期实际参数：int1, int20, int40, int50
    // echo4 会返回第 4 个参数，即 int50
    CVar r1 = FakeluaCallByName(&s, TEST_JIT_TYPE, "echo4", 3, int1, multi_two_a, multi_two_b);
    ASSERT_EQ(r1.type_, static_cast<int>(VarType::Int));
    ASSERT_EQ(r1.data_.i, 50);

    // 3. 非末尾空 Multi 的覆盖：
    // expected_arg_count = 2, 传 2 个参数：multi_empty (非末尾，填充为 Nil), int100
    // 预期实际参数：Nil, int100
    // echo2 返回第 2 个参数，即 int100
    CVar r2 = FakeluaCallByName(&s, TEST_JIT_TYPE, "echo2", 2, multi_empty, int100);
    ASSERT_EQ(r2.type_, static_cast<int>(VarType::Int));
    ASSERT_EQ(r2.data_.i, 100);

    // 4. 填充 Nil padding 的覆盖：
    // expected_arg_count = 3, 传 2 个参数：int100, multi_one (末尾展开为 1 个 int20)，剩余 1 个由 while 填充为 Nil
    // 预期实际参数：int100, int20, Nil
    // echo3 返回第 3 个参数，即 Nil
    CVar r3 = FakeluaCallByName(&s, TEST_JIT_TYPE, "echo3", 2, int100, multi_one);
    ASSERT_EQ(AsVar(r3).Type(), VarType::Nil);

    // 5. 末尾 Multi 展开后超过 32：抛错，不截断（截断会让实参对错位）。
    VarMulti *m_huge = VarMulti::AllocTemp(&s, 20);
    for (int i = 0; i < 20; ++i) {
        m_huge->GetVars()[i] = int1;
    }
    CVar multi_huge;
    multi_huge.type_ = static_cast<int>(VarType::Multi);
    multi_huge.data_.m = m_huge;

    s.GetVM().RegisterFunction(VmFunction("fnv32", 32, TEST_JIT_TYPE, reinterpret_cast<void *>(&VmFnEcho32), {}));

    // 31 个 int + 末尾 20 元 Multi → 摊平 51 个参数
    EXPECT_THROW((void) FakeluaCallByName(&s, TEST_JIT_TYPE, "fnv32", 32, int1, int1, int1, int1, int1, int1, int1, int1, int1, int1, int1, int1, int1, int1, int1, int1, int1, int1, int1, int1, int1,
                                          int1, int1, int1, int1, int1, int1, int1, int1, int1, int1, multi_huge),
                 std::exception);
}

// ============================================================================
// ThrowIfMultiCVar: 检测 CVar 为 Multi 时抛出异常
// ============================================================================
TEST(runtime, throw_if_multi_cvar_rejects_multi_type) {
    State s;
    VarMulti *m = VarMulti::AllocTemp(&s, 1);
    m->GetVars()[0] = inter::NativeToFakeluaInt(&s, 42);
    CVar multi;
    multi.type_ = static_cast<int>(VarType::Multi);
    multi.data_.m = m;

    EXPECT_THROW(inter::ThrowIfMultiCVar(multi), std::exception);
}

TEST(runtime, throw_if_multi_cvar_allows_non_multi) {
    State s;
    CVar normal = inter::NativeToFakeluaInt(&s, 42);
    EXPECT_NO_THROW(inter::ThrowIfMultiCVar(normal));
}

// ============================================================================
// SetMultiCVarElement / GetMultiCVarElement / GetMultiCVarCount 错误路径
// ============================================================================
TEST(runtime, set_multi_element_wrong_type_throws) {
    State s;
    CVar not_multi = inter::NativeToFakeluaInt(&s, 42);
    CVar dummy;
    EXPECT_THROW(inter::SetMultiCVarElement(not_multi, 0, dummy), std::exception);
}

TEST(runtime, set_multi_element_out_of_range_throws) {
    State s;
    CVar multi = inter::AllocMultiCVar(&s, 2);
    CVar dummy;
    EXPECT_THROW(inter::SetMultiCVarElement(multi, 5, dummy), std::exception);
}

TEST(runtime, get_multi_element_wrong_type_throws) {
    State s;
    CVar not_multi = inter::NativeToFakeluaInt(&s, 42);
    EXPECT_THROW(inter::GetMultiCVarElement(not_multi, 0), std::exception);
}

TEST(runtime, get_multi_element_out_of_range_throws) {
    State s;
    CVar multi = inter::AllocMultiCVar(&s, 2);
    inter::SetMultiCVarElement(multi, 0, inter::NativeToFakeluaInt(&s, 10));
    inter::SetMultiCVarElement(multi, 1, inter::NativeToFakeluaInt(&s, 20));
    EXPECT_THROW(inter::GetMultiCVarElement(multi, 5), std::exception);
}

TEST(runtime, get_multi_count_wrong_type_throws) {
    State s;
    CVar not_multi = inter::NativeToFakeluaInt(&s, 42);
    EXPECT_THROW(inter::GetMultiCVarCount(not_multi), std::exception);
}

// ============================================================================
// FakeluaCallByName vararg 路径
// ============================================================================
static CVar VmFnVarargSum(VarClosure *_CL, CVar a1, CVar vararg_multi) {
    State s;
    int64_t sum = inter::FakeluaToNative<int64_t>(&s, a1);
    if (vararg_multi.type_ == static_cast<int>(VarType::Multi)) {
        VarMulti *m = vararg_multi.data_.m;
        for (uint32_t i = 0; i < m->GetCount(); ++i) {
            sum += inter::FakeluaToNative<int64_t>(&s, m->GetVars()[i]);
        }
    }
    return inter::NativeToFakeluaInt(&s, sum);
}

TEST(runtime, fakelua_call_by_name_vararg_path) {
    State s;
    s.GetVM().RegisterFunction(VmFunction("vararg_sum", 2, TEST_JIT_TYPE, reinterpret_cast<void *>(&VmFnVarargSum), {}, true));

    // 场景1：传入 1 个固定参数 + 2 个 vararg 参数（auto-pack 为 Multi）
    CVar r1 = FakeluaCallByName(&s, TEST_JIT_TYPE, "vararg_sum", 3, inter::NativeToFakeluaInt(&s, 10), inter::NativeToFakeluaInt(&s, 20), inter::NativeToFakeluaInt(&s, 30));
    ASSERT_EQ(r1.type_, static_cast<int>(VarType::Int));
    ASSERT_EQ(r1.data_.i, 60);// 10 + 20 + 30

    // 场景2：只传固定参数，vararg 为空
    CVar r2 = FakeluaCallByName(&s, TEST_JIT_TYPE, "vararg_sum", 1, inter::NativeToFakeluaInt(&s, 42));
    ASSERT_EQ(r2.type_, static_cast<int>(VarType::Int));
    ASSERT_EQ(r2.data_.i, 42);

    // Multi 指针为空时按“没有值”处理，不能解引用崩溃。
    CVar multi_null;
    multi_null.type_ = static_cast<int>(VarType::Multi);
    multi_null.flag_ = 0;
    multi_null.data_.m = nullptr;
    CVar r3 = FakeluaCallByName(&s, TEST_JIT_TYPE, "vararg_sum", 2, inter::NativeToFakeluaInt(&s, 7), multi_null);
    ASSERT_EQ(r3.type_, static_cast<int>(VarType::Int));
    ASSERT_EQ(r3.data_.i, 7);

    // 非末尾的空 Multi 取成 nil，同样不能解引用。
    s.GetVM().RegisterFunction(VmFunction("echo2_null", 2, TEST_JIT_TYPE, reinterpret_cast<void *>(&VmFnEchoArg2), {}));
    CVar r4 = FakeluaCallByName(&s, TEST_JIT_TYPE, "echo2_null", 2, multi_null, inter::NativeToFakeluaInt(&s, 100));
    ASSERT_EQ(r4.type_, static_cast<int>(VarType::Int));
    ASSERT_EQ(r4.data_.i, 100);
}

// Regression for FlFastAlloc / HeapAllocator offset desync (PR #46 / 23addcc):
// FlFastAlloc bumps slot_->curr without updating current_block_offset_. Without
// syncing at Alloc entry, the next C++ Alloc reuses the same block range and
// overlaps the JIT allocation (table corruption / SEGV in ForEachKV).
TEST(runtime, heap_allocator_syncs_offset_from_flfastalloc_slot) {
    FlHeapSlot slot;
    HeapAllocator alloc(&slot);

    void *p0 = alloc.Alloc(64);
    ASSERT_NE(p0, nullptr);
    ASSERT_NE(slot.curr, nullptr);
    ASSERT_NE(slot.end, nullptr);

    // Simulate JIT FlFastAlloc: advance curr only.
    constexpr size_t kFast = 256;
    ASSERT_GE(static_cast<size_t>(slot.end - slot.curr), kFast);
    char *fast_start = slot.curr;
    slot.curr = fast_start + kFast;
    char *stale_without_sync = fast_start;// would be the next C++ return without sync

    void *p1 = alloc.Alloc(128);
    ASSERT_NE(p1, nullptr);
    auto *p1c = static_cast<char *>(p1);

    // Must start at/after the FlFastAlloc bump, not at the stale pre-bump offset.
    EXPECT_GE(p1c, fast_start + kFast);
    EXPECT_NE(p1c, stale_without_sync);

    // Poison both ranges; overlapping reuse would corrupt the "JIT" region.
    std::memset(fast_start, 0xAB, kFast);
    std::memset(p1c, 0xCD, 128);
    for (size_t i = 0; i < kFast; ++i) {
        EXPECT_EQ(static_cast<unsigned char>(fast_start[i]), 0xAB) << "overlap at " << i;
    }
    for (size_t i = 0; i < 128; ++i) {
        EXPECT_EQ(static_cast<unsigned char>(p1c[i]), 0xCD) << "cpp corrupt at " << i;
    }
}

// Same desync across several FlFastAlloc-sized bumps interleaved with C++ Alloc.
TEST(runtime, heap_allocator_syncs_offset_under_interleaved_bumps) {
    FlHeapSlot slot;
    HeapAllocator alloc(&slot);

    ASSERT_NE(alloc.Alloc(32), nullptr);
    std::vector<std::pair<char *, size_t>> fast_regions;
    std::vector<char *> cpp_ptrs;

    for (int round = 0; round < 32; ++round) {
        const size_t fast_n = 48 + static_cast<size_t>(round) * 8;
        ASSERT_NE(slot.curr, nullptr);
        ASSERT_GE(static_cast<size_t>(slot.end - slot.curr), fast_n);
        char *fast = slot.curr;
        slot.curr = fast + fast_n;
        fast_regions.emplace_back(fast, fast_n);

        void *p = alloc.Alloc(64 + static_cast<size_t>(round));
        ASSERT_NE(p, nullptr);
        auto *pc = static_cast<char *>(p);
        EXPECT_GE(pc, fast + fast_n);
        cpp_ptrs.push_back(pc);
    }

    for (size_t i = 0; i < fast_regions.size(); ++i) {
        std::memset(fast_regions[i].first, static_cast<int>(0xA0 + (i & 0x0f)), fast_regions[i].second);
    }
    for (size_t i = 0; i < cpp_ptrs.size(); ++i) {
        std::memset(cpp_ptrs[i], static_cast<int>(0xC0 + (i & 0x0f)), 64 + i);
    }
    for (size_t i = 0; i < fast_regions.size(); ++i) {
        const auto fill = static_cast<unsigned char>(0xA0 + (i & 0x0f));
        for (size_t j = 0; j < fast_regions[i].second; ++j) {
            EXPECT_EQ(static_cast<unsigned char>(fast_regions[i].first[j]), fill);
        }
    }
}

TEST(runtime, interp_runtime_error_paths) {
    FakeluaStateGuard guard;
    auto *s = guard.GetState();

    EXPECT_THROW(interp_rt::UnLen(interp_rt::Int(1)), std::exception);
    EXPECT_THROW(interp_rt::GetTable(s, interp_rt::Int(1), interp_rt::Int(1)), std::exception);
    EXPECT_THROW(interp_rt::GetTable(s, interp_rt::NewTable(s), interp_rt::Nil()), std::exception);
    CVar nan_key{};
    nan_key.type_ = interp_rt::kFloat;
    nan_key.data_.f = std::numeric_limits<double>::quiet_NaN();
    EXPECT_THROW(interp_rt::GetTable(s, interp_rt::NewTable(s), nan_key), std::exception);
    EXPECT_THROW(interp_rt::SetTable(s, interp_rt::Int(1), interp_rt::Int(1), interp_rt::Int(1)), std::exception);
    EXPECT_THROW(interp_rt::SetTable(s, interp_rt::NewTable(s), interp_rt::Nil(), interp_rt::Int(1)), std::exception);
    EXPECT_THROW(interp_rt::TableEntryCount(interp_rt::Int(1)), std::exception);

    CVar tbl = interp_rt::NewTable(s);
    // non-multi expand path
    interp_rt::TableExpandMulti(s, tbl, 1, interp_rt::Int(42));
    EXPECT_EQ(table::TableHelper::GetTableInt(s, tbl, 1).data_.i, 42);

    // CombineMulti / MakeMulti with nested empty multi
    CVar empty_multi = inter::AllocMultiCVar(s, 0);
    CVar prefix[1] = {empty_multi};
    CVar combined = interp_rt::CombineMulti(s, prefix, 1, empty_multi);
    EXPECT_EQ(combined.type_, interp_rt::kMulti);
    CVar vals[2] = {empty_multi, interp_rt::Int(7)};
    CVar made = interp_rt::MakeMulti(s, vals, 2);
    EXPECT_EQ(made.type_, interp_rt::kMulti);
}

TEST(runtime, vm_ops_for_and_arith_edges) {
    using namespace interp_rt;
    (void) Nil();
    (void) Bool(true);
    (void) Int(1);
    (void) Float(1.5);

    EXPECT_THROW(CheckInt(Bool(true)), std::exception);
    EXPECT_EQ(BinAdd(Int(1), Int(2)).data_.i, 3);
    EXPECT_EQ(BinSub(Int(5), Int(3)).data_.i, 2);
    EXPECT_EQ(BinMul(Int(4), Int(5)).data_.i, 20);

    EXPECT_THROW(ForStepPositive(Int(0)), std::exception);
    EXPECT_THROW(ForStepPositive(Float(0.0)), std::exception);
    EXPECT_THROW(ForStepPositive(Bool(true)), std::exception);
    EXPECT_TRUE(ForStepPositive(Int(1)));
    EXPECT_FALSE(ForStepPositive(Int(-1)));
    EXPECT_TRUE(ForLoopInRange(Int(1), Int(3), Int(1)));
    EXPECT_TRUE(ForLoopInRange(Int(3), Int(1), Int(-1)));

    bool skip = false;
    EXPECT_EQ(ForLimitToInt(Float(std::numeric_limits<double>::infinity()), -1, &skip), 0);
    EXPECT_TRUE(skip);
    skip = false;
    EXPECT_EQ(ForLimitToInt(Float(std::numeric_limits<double>::infinity()), 1, &skip), std::numeric_limits<int64_t>::max());
    skip = false;
    EXPECT_EQ(ForLimitToInt(Float(-std::numeric_limits<double>::infinity()), 1, &skip), 0);
    EXPECT_TRUE(skip);
    skip = false;
    EXPECT_EQ(ForLimitToInt(Float(-std::numeric_limits<double>::infinity()), -1, &skip), std::numeric_limits<int64_t>::min());
    skip = false;
    EXPECT_EQ(ForLimitToInt(Float(1e300), -1, &skip), 0);
    EXPECT_TRUE(skip);
    skip = false;
    EXPECT_EQ(ForLimitToInt(Float(1e300), 1, &skip), std::numeric_limits<int64_t>::max());
    skip = false;
    EXPECT_EQ(ForLimitToInt(Float(-1e300), 1, &skip), 0);
    EXPECT_TRUE(skip);
    skip = false;
    EXPECT_EQ(ForLimitToInt(Float(-1e300), -1, &skip), std::numeric_limits<int64_t>::min());

    CVar idx = Int(1);
    CVar limit = Int(3);
    CVar step = Int(0);
    CVar loopvar{};
    EXPECT_THROW(ForPrep(idx, limit, step, loopvar), std::exception);
    idx = Float(1.0);
    limit = Float(3.0);
    step = Float(0.0);
    EXPECT_THROW(ForPrep(idx, limit, step, loopvar), std::exception);
}

TEST(runtime, multireturn_argument_limit_is_checked_for_named_and_closure_calls) {
    FakeluaStateGuard state;
    auto *s = state.GetState();
    RegisterNativeFunction(s, "runtime_opaque_closure", 1, false, [](State *, CVar *args, int) { return args[0]; });
    RegisterNativeFunction(s, "runtime_arg_count", 0, true, [](State *s, CVar *, int n) { return inter::NativeToFakeluaInt(s, n); });
    RegisterNativeFunction(s, "runtime_expanded_values", 1, false, [](State *s, CVar *args, int) {
        const int count = static_cast<int>(inter::CVarToInteger(args[0]));
        CVar result = inter::AllocMultiCVar(s, count);
        for (int i = 0; i < count; ++i) inter::SetMultiCVarElement(result, i, inter::NativeToFakeluaInt(s, 1));
        return result;
    });
    std::string prefix;
    for (size_t i = 1; i < kMaxFunctionInputParams; ++i) prefix += "1,";
    std::string source = "function named_arity_target(...) return runtime_arg_count(...) end\n";
    for (bool closure: {false, true}) {
        for (bool tail: {false, true}) {
            const std::string name = std::string(closure ? "closure" : "named") + (tail ? "_tail" : "_regular");
            source += "function limit_" + name + "(count)\n";
            if (closure) source += "local target = runtime_opaque_closure(function(...) return runtime_arg_count(...) end)\n";
            const std::string call = (closure ? "target(" : "named_arity_target(") + prefix + "runtime_expanded_values(count))";
            source += tail ? "return " + call + "\n" : "local result = " + call + "\nreturn result\n";
            source += "end\n";
        }
    }
    CompileString(s, source, {});
    for (auto backend: AllJitTypes()) {
        for (const char *suffix: {"named_regular", "named_tail", "closure_regular", "closure_tail"}) {
            SCOPED_TRACE(::testing::Message() << JitTypeName(backend) << " " << suffix);
            const std::string name = std::string("limit_") + suffix;
            int64_t result = 0;
            Call(s, backend, name, result, 1);
            EXPECT_EQ(result, kMaxFunctionInputParams);
            EXPECT_THROW(Call(s, backend, name, result, 2), std::exception);
        }
    }
}

TEST(runtime, interpreter_bytecode_globals_and_explicit_throw_locations) {
    FakeluaStateGuard state;
    auto *s = state.GetState();
    InterpUnit unit;
    unit.state = s;
    unit.file_name = "bytecode-contract.lua";
    FuncProto function;
    function.unit = &unit;
    function.max_stack = 1;
    // Constant-pool names may use ordinary runtime strings as well as intern IDs.
    function.constants = {inter::NativeToFakeluaString(s, "_VERSION")};
    function.code = {{Op::GETGLOBAL, 0, 0, 0, 0}, {Op::RETURN, 0, 1}};
    EXPECT_TRUE(inter::CVarToString(InterpreterExecute(s, &function, nullptr, 0, nullptr), "").starts_with("Fakelua "));
    function.constants[0] = inter::NativeToFakeluaString(s, "missing_global");
    EXPECT_EQ(InterpreterExecute(s, &function, nullptr, 0, nullptr).type_, static_cast<int>(VarType::Nil));
    function.constants.push_back(inter::NativeToFakeluaInt(s, 19));
    function.code = {{Op::LOADK, 0, 0, 0, 1}, {Op::SETGLOBAL, 0, 0, 0, 0}, {Op::GETGLOBAL, 0, 0, 0, 0}, {Op::RETURN, 0, 1}};
    EXPECT_EQ(inter::CVarToInteger(InterpreterExecute(s, &function, nullptr, 0, nullptr)), 19);
    EXPECT_EQ(inter::CVarToInteger(unit.globals.at("missing_global")), 19);
    function.constants[0] = inter::NativeToFakeluaString(s, "explicit bytecode error");
    function.code = {{Op::THROW, 0, 0, 0, 0}};
    function.lineinfo = {41};
    try {
        (void) InterpreterExecute(s, &function, nullptr, 0, nullptr);
        FAIL() << "THROW opcode did not throw";
    } catch (const std::exception &error) {
        EXPECT_NE(std::string(error.what()).find("explicit bytecode error"), std::string::npos);
        EXPECT_NE(std::string(error.what()).find("bytecode-contract.lua:41"), std::string::npos);
    }
}

TEST(runtime, interpreter_bytecode_empty_table_entry_returns_nil_pair) {
    FakeluaStateGuard state;
    InterpUnit unit;
    unit.state = state.GetState();
    FuncProto function;
    function.unit = &unit;
    function.max_stack = 4;
    function.constants = {inter::NativeToFakeluaInt(state.GetState(), 0)};
    function.code = {{Op::NEWTABLE, 0}, {Op::LOADK, 3, 0, 0, 0}, {Op::TABENT, 0, 1, 2, 3}, {Op::MAKEMULTI, 1, 2}, {Op::RETURN, 1}};
    CVar result = InterpreterExecute(state.GetState(), &function, nullptr, 0, nullptr);
    ASSERT_EQ(result.type_, static_cast<int>(VarType::Multi));
    ASSERT_EQ(inter::GetMultiCVarCount(result), 2);
    EXPECT_EQ(inter::GetMultiCVarElement(result, 0).type_, static_cast<int>(VarType::Nil));
    EXPECT_EQ(inter::GetMultiCVarElement(result, 1).type_, static_cast<int>(VarType::Nil));
}

TEST(runtime, interpreter_bytecode_lazy_capture_cell_remains_shared) {
    FakeluaStateGuard state;
    InterpUnit unit;
    unit.state = state.GetState();
    FuncProto child;
    child.unit = &unit;
    child.max_stack = 1;
    child.upvalues = {{true, 0}};
    child.code = {{Op::GETUPVAL, 0, 0}, {Op::RETURN, 0, 1}};
    FuncProto parent;
    parent.unit = &unit;
    parent.max_stack = 2;
    parent.uses_boxes = true;
    parent.constants = {inter::NativeToFakeluaInt(state.GetState(), 42), inter::NativeToFakeluaInt(state.GetState(), 7)};
    parent.child_protos = {&child};
    parent.code = {{Op::LOADK, 0, 0, 0, 0}, {Op::CLOSURE, 1, 0, 0, 0}, {Op::LOADK, 0, 0, 0, 1}, {Op::RETURN, 1, 1}};
    CVar closure = InterpreterExecute(state.GetState(), &parent, nullptr, 0, nullptr);
    ASSERT_EQ(closure.type_, static_cast<int>(VarType::Closure));
    EXPECT_EQ(inter::CVarToInteger(InterpreterExecute(state.GetState(), &child, nullptr, 0, closure.data_.cl)), 7);
    // A bytecode producer that forgets the capture-storage flag must get a
    // deterministic validation error, not an invalid box-pointer dereference.
    parent.uses_boxes = false;
    EXPECT_THROW(InterpreterExecute(state.GetState(), &parent, nullptr, 0, nullptr), std::exception);
}

TEST(runtime, interpreter_bytecode_empty_functions_upvalues_and_box_validation) {
    FakeluaStateGuard state;
    InterpUnit unit;
    unit.state = state.GetState();
    FuncProto function;
    function.unit = &unit;
    function.max_stack = 1;
    EXPECT_EQ(InterpreterExecute(state.GetState(), &function, nullptr, 0, nullptr).type_, static_cast<int>(VarType::Nil));
    function.code = {{Op::GETUPVAL, 0, 0}, {Op::RETURN, 0, 1}};
    EXPECT_EQ(InterpreterExecute(state.GetState(), &function, nullptr, 0, nullptr).type_, static_cast<int>(VarType::Nil));
    function.code = {{Op::NEWBOX, 0}, {Op::RETURN, 0, 1}};
    EXPECT_THROW(InterpreterExecute(state.GetState(), &function, nullptr, 0, nullptr), std::exception);
    function.uses_boxes = true;
    EXPECT_EQ(InterpreterExecute(state.GetState(), &function, nullptr, 0, nullptr).type_, static_cast<int>(VarType::Nil));
    function.uses_boxes = false;
    function.constants = {inter::NativeToFakeluaString(state.GetState(), "unresolved_bytecode_target")};
    for (const auto operation: {Op::CALLNAME, Op::TAILNAME, Op::TAIL}) {
        function.code = {{operation, 0, 33}};
        EXPECT_THROW(InterpreterExecute(state.GetState(), &function, nullptr, 0, nullptr), std::exception);
    }
}

TEST(runtime, interpreter_tail_call_flattens_nonfinal_multi_and_missing_named_backend) {
    FakeluaStateGuard state;
    CompileString(state.GetState(), "function tail_abi_target(first, second) return first, second end", {});
    InterpUnit unit;
    unit.state = state.GetState();
    FuncProto function;
    function.unit = &unit;
    function.param_count = 2;
    function.max_stack = 2;
    function.constants = {inter::NativeToFakeluaString(state.GetState(), "tail_abi_target")};
    function.code = {{Op::TAILNAME, 0, 2, 0, 0}};
    CVar values[] = {inter::AllocMultiCVar(state.GetState(), 2), inter::NativeToFakeluaInt(state.GetState(), 9)};
    inter::SetMultiCVarElement(values[0], 0, inter::NativeToFakeluaInt(state.GetState(), 7));
    inter::SetMultiCVarElement(values[0], 1, inter::NativeToFakeluaInt(state.GetState(), 8));
    CVar result = InterpreterExecute(state.GetState(), &function, values, 2, nullptr);
    EXPECT_EQ(inter::CVarToInteger(inter::GetMultiCVarElement(result, 0)), 7);
    EXPECT_EQ(inter::CVarToInteger(inter::GetMultiCVarElement(result, 1)), 9);
    values[0] = inter::AllocMultiCVar(state.GetState(), 0);
    result = InterpreterExecute(state.GetState(), &function, values, 2, nullptr);
    EXPECT_EQ(inter::GetMultiCVarElement(result, 0).type_, static_cast<int>(VarType::Nil));
    EXPECT_EQ(inter::CVarToInteger(inter::GetMultiCVarElement(result, 1)), 9);
    values[0] = inter::NativeToFakeluaInt(state.GetState(), 7);
    function.code[0].b = 1;
    EXPECT_THROW(InterpreterExecute(state.GetState(), &function, values, 2, nullptr), std::exception);
    CompileConfig config;
    DisableAllJit(config);
    config.disable_jit[JIT_GCC] = false;
    CompileString(state.GetState(), "function gcc_only_tail_target(value) return value end", config);
    function.constants[0] = inter::NativeToFakeluaString(state.GetState(), "gcc_only_tail_target");
    EXPECT_THROW(InterpreterExecute(state.GetState(), &function, values, 2, nullptr), std::exception);
}

TEST(runtime, generated_call_abi_rejects_out_of_range_argument_metadata) {
    FakeluaStateGuard state;
    CompileString(state.GetState(), "function host_abi_target() return 7 end", {});
    void *address = state.GetState()->GetVM().GetFunction("host_abi_target").GetAddr(JIT_GCC);
    ASSERT_NE(address, nullptr);
    EXPECT_THROW(inter::DispatchCall(state.GetState(), address, nullptr, 33, JIT_GCC), std::exception);
    CVar closure = interp_rt::MakeClosure(state.GetState(), address, 0, 33, false, nullptr);
    EXPECT_THROW(inter::DispatchCallClosure(state.GetState(), closure.data_.cl, nullptr, 0, JIT_GCC), std::exception);
}

TEST(runtime, host_native_call_flattens_nonfinal_multi_and_nested_empty_values) {
    FakeluaStateGuard state;
    RegisterNativeFunction(state.GetState(), "host_multi_pair", 2, false, [](State *s, CVar *args, int count) {
        EXPECT_EQ(count, 2);
        EXPECT_EQ(inter::CVarToInteger(args[1]), 9);
        return args[0];
    });
    CVar args[] = {inter::AllocMultiCVar(state.GetState(), 2), inter::NativeToFakeluaInt(state.GetState(), 9)};
    inter::SetMultiCVarElement(args[0], 0, inter::NativeToFakeluaInt(state.GetState(), 7));
    inter::SetMultiCVarElement(args[0], 1, inter::NativeToFakeluaInt(state.GetState(), 8));
    EXPECT_EQ(inter::CVarToInteger(CallByNameArgs(state.GetState(), JIT_INTERP, "host_multi_pair", 2, args)), 7);
    args[0] = inter::AllocMultiCVar(state.GetState(), 0);
    EXPECT_EQ(CallByNameArgs(state.GetState(), JIT_INTERP, "host_multi_pair", 2, args).type_, static_cast<int>(VarType::Nil));
    CVar nested[] = {inter::NativeToFakeluaInt(state.GetState(), 1), args[0]};
    EXPECT_EQ(inter::GetNativeArg(state.GetState(), nested, 2, 1).type_, static_cast<int>(VarType::Nil));
}

namespace {

struct FlbcWriter {
    std::string buf;

    void WriteRaw(std::string_view sv) {
        buf.append(sv.data(), sv.size());
    }
    void WriteU8(uint8_t v) {
        buf.push_back(static_cast<char>(v));
    }
    void WriteU16(uint16_t v) {
        WriteU8(static_cast<uint8_t>(v & 0xff));
        WriteU8(static_cast<uint8_t>((v >> 8) & 0xff));
    }
    void WriteU32(uint32_t v) {
        for (int i = 0; i < 4; ++i) {
            WriteU8(static_cast<uint8_t>((v >> (i * 8)) & 0xff));
        }
    }
    void WriteI32(int32_t v) {
        WriteU32(static_cast<uint32_t>(v));
    }
    void WriteI64(int64_t v) {
        const uint64_t uv = static_cast<uint64_t>(v);
        for (int i = 0; i < 8; ++i) {
            WriteU8(static_cast<uint8_t>((uv >> (i * 8)) & 0xff));
        }
    }
    void WriteString(std::string_view s) {
        WriteU32(static_cast<uint32_t>(s.size()));
        WriteRaw(s);
    }
    void WriteInst(Op op, uint8_t a, uint8_t b, uint8_t c, int32_t sbx, int32_t line = 1) {
        WriteU8(static_cast<uint8_t>(op));
        WriteU8(a);
        WriteU8(b);
        WriteU8(c);
        WriteI32(sbx);
        WriteI32(line);
    }
};

std::string MakeReturnIntProtoBlob(const std::string &export_name, int64_t ret_val, bool with_init = false) {
    FlbcWriter w;
    w.WriteRaw("FLBC0001");
    w.WriteU32(1);// 1 global
    w.WriteString("g_rt_var");

    const uint32_t n_protos = with_init ? 2u : 1u;
    w.WriteU32(n_protos);

    // Proto 0: export_name() -> return ret_val
    w.WriteString(export_name);
    w.WriteU32(0);// param_count
    w.WriteU8(0); // is_vararg
    w.WriteU32(8);// max_stack
    w.WriteU8(0); // uses_boxes
    w.WriteU32(8);// constants covering all tags: nil, bool, int, float(normal/inf/-inf/nan), string
    w.WriteU8(0); // tag 0: nil
    w.WriteU8(1);
    w.WriteU8(1); // tag 1: bool true
    w.WriteU8(2);
    w.WriteI64(ret_val);// tag 2: int
    w.WriteU8(3);
    w.WriteString("1.5");
    w.WriteU8(3);
    w.WriteString("inf");
    w.WriteU8(3);
    w.WriteString("-inf");
    w.WriteU8(3);
    w.WriteString("nan");
    w.WriteU8(4);
    w.WriteString("hello_bc");
    w.WriteU32(0);// upvals
    w.WriteU32(0);// children
    w.WriteU32(2);// code: LOADK r0, k2; RETURN r0, 1
    w.WriteInst(Op::LOADK, 0, 0, 0, 2, 10);
    w.WriteInst(Op::RETURN, 0, 1, 0, 0, 11);

    if (with_init) {
        // Proto 1: init proto -> just RETURN 0, 0
        w.WriteString("__fakelua_init");
        w.WriteU32(0);
        w.WriteU8(0);
        w.WriteU32(4);
        w.WriteU8(0);
        w.WriteU32(0);// consts
        w.WriteU32(1);// 1 upval descriptor
        w.WriteU8(1);
        w.WriteU16(0);
        w.WriteU32(1);// 1 child proto (idx 0)
        w.WriteU32(0);
        w.WriteU32(1);// code
        w.WriteInst(Op::RETURN, 0, 0, 0, 0, 1);
    }

    w.WriteU32(1);// 1 local func
    w.WriteString("local_helper");
    w.WriteU32(0);
    w.WriteU32(1);// 1 export
    w.WriteString(export_name);
    w.WriteU32(0);
    w.WriteI32(with_init ? 1 : -1);// init_idx
    return w.buf;
}

std::string MakeCallNativeBlob(const std::string &export_name, const std::string &callee, uint8_t argc, int64_t arg0, int64_t ret_val) {
    FlbcWriter w;
    w.WriteRaw("FLBC0001");
    w.WriteU32(0);// globals
    w.WriteU32(1);// 1 proto
    w.WriteString(export_name);
    w.WriteU32(0);
    w.WriteU8(0);
    w.WriteU32(8);
    w.WriteU8(0);
    w.WriteU32(3);// consts: k0=callee, k1=arg0, k2=ret_val
    w.WriteU8(4);
    w.WriteString(callee);
    w.WriteU8(2);
    w.WriteI64(arg0);
    w.WriteU8(2);
    w.WriteI64(ret_val);
    w.WriteU32(0);// upvals
    w.WriteU32(0);// children
    w.WriteU32(4);// code: LOADK r1, k1; CALL_NAME r0, k0 (sbx=0), b=1 arg; LOADK r0, k2; RETURN r0, 1
    w.WriteInst(Op::LOADK, 0, 0, 0, 1, 1);
    w.WriteInst(Op::CALLNAME, 0, argc, 1, 0, 2);
    w.WriteInst(Op::LOADK, 0, 0, 0, 2, 3);
    w.WriteInst(Op::RETURN, 0, 1, 0, 0, 4);
    w.WriteU32(0);// local funcs
    w.WriteU32(1);// exports
    w.WriteString(export_name);
    w.WriteU32(0);
    w.WriteI32(-1);
    return w.buf;
}

std::string MakeThrowBlob(const std::string &export_name) {
    FlbcWriter w;
    w.WriteRaw("FLBC0001");
    w.WriteU32(0);
    w.WriteU32(1);
    w.WriteString(export_name);
    w.WriteU32(0);
    w.WriteU8(0);
    w.WriteU32(8);
    w.WriteU8(0);
    w.WriteU32(2);// k0="error", k1="boom"
    w.WriteU8(4);
    w.WriteString("error");
    w.WriteU8(4);
    w.WriteString("boom");
    w.WriteU32(0);
    w.WriteU32(0);
    w.WriteU32(3);
    w.WriteInst(Op::LOADK, 0, 0, 0, 1, 1);
    w.WriteInst(Op::CALLNAME, 0, 1, 1, 0, 2);
    w.WriteInst(Op::RETURN, 0, 0, 0, 0, 3);
    w.WriteU32(0);
    w.WriteU32(1);
    w.WriteString(export_name);
    w.WriteU32(0);
    w.WriteI32(-1);
    return w.buf;
}

}// namespace

TEST(runtime, flua_rt_bytecode_loader_constants_and_error_paths) {
    FakeluaStateGuard host;
    State *s = host.GetState();
    runtime::RegisterSelfhostRuntimeApi(s);

    // Direct LoadBytecodeIntoState with all constant tags, upvals, children, local funcs, and init proto
    {
        FakeluaStateGuard child;
        const std::string blob = MakeReturnIntProtoBlob("main.answer", 42, true);
        runtime::LoadBytecodeIntoState(child.GetState(), blob, "direct_bc.lua");
        int64_t ans = 0;
        Call(child.GetState(), JIT_INTERP, "main.answer", ans);
        EXPECT_EQ(ans, 42);
    }

    // Error paths on malformed bytecode streams
    {
        FakeluaStateGuard child;
        EXPECT_THROW(runtime::LoadBytecodeIntoState(child.GetState(), "BAD", "bad.lua"), std::exception);
        EXPECT_THROW(runtime::LoadBytecodeIntoState(child.GetState(), "FLBC0001", "trunc.lua"), std::exception);

        // Unknown constant tag
        FlbcWriter bad_tag;
        bad_tag.WriteRaw("FLBC0001");
        bad_tag.WriteU32(0);
        bad_tag.WriteU32(1);
        bad_tag.WriteString("f");
        bad_tag.WriteU32(0);
        bad_tag.WriteU8(0);
        bad_tag.WriteU32(4);
        bad_tag.WriteU8(0);
        bad_tag.WriteU32(1);
        bad_tag.WriteU8(99);
        EXPECT_THROW(runtime::LoadBytecodeIntoState(child.GetState(), bad_tag.buf, "bad_tag.lua"), std::exception);

        // Invalid opcode
        FlbcWriter bad_op;
        bad_op.WriteRaw("FLBC0001");
        bad_op.WriteU32(0);
        bad_op.WriteU32(1);
        bad_op.WriteString("f");
        bad_op.WriteU32(0);
        bad_op.WriteU8(0);
        bad_op.WriteU32(4);
        bad_op.WriteU8(0);
        bad_op.WriteU32(0);
        bad_op.WriteU32(0);
        bad_op.WriteU32(0);
        bad_op.WriteU32(1);
        bad_op.WriteU8(255);
        EXPECT_THROW(runtime::LoadBytecodeIntoState(child.GetState(), bad_op.buf, "bad_op.lua"), std::exception);

        // Out-of-range child proto index
        auto make_bad_idx = [](int which) {
            FlbcWriter w;
            w.WriteRaw("FLBC0001");
            w.WriteU32(0);
            w.WriteU32(1);
            w.WriteString("f");
            w.WriteU32(0);
            w.WriteU8(0);
            w.WriteU32(4);
            w.WriteU8(0);
            w.WriteU32(0);
            w.WriteU32(0);
            w.WriteU32(which == 0 ? 1u : 0u);
            if (which == 0) w.WriteU32(99);
            w.WriteU32(0);
            w.WriteU32(which == 1 ? 1u : 0u);
            if (which == 1) {
                w.WriteString("lf");
                w.WriteU32(99);
            }
            w.WriteU32(which == 2 ? 1u : 0u);
            if (which == 2) {
                w.WriteString("ef");
                w.WriteU32(99);
            }
            w.WriteI32(which == 3 ? 99 : -1);
            return w.buf;
        };
        EXPECT_THROW(runtime::LoadBytecodeIntoState(child.GetState(), make_bad_idx(0), "bad_child.lua"), std::exception);
        EXPECT_THROW(runtime::LoadBytecodeIntoState(child.GetState(), make_bad_idx(1), "bad_local.lua"), std::exception);
        EXPECT_THROW(runtime::LoadBytecodeIntoState(child.GetState(), make_bad_idx(2), "bad_export.lua"), std::exception);
        EXPECT_THROW(runtime::LoadBytecodeIntoState(child.GetState(), make_bad_idx(3), "bad_init.lua"), std::exception);
    }

    // Via flua_rt.* Lua API: create_vm, set_log_level, load_bc (success + invalid vm_id + bad blob), destroy_vm
    CompileConfig cfg;
    cfg.disable_jit[JIT_TCC] = true;
    cfg.disable_jit[JIT_GCC] = true;
    CompileString(s, R"LUA(
package "rt_bc_test"
function run_bad_bc()
    flua_rt.set_log_level(4)
    local vm = flua_rt.create_vm(4, {"arg1", "arg2"})
    local ok1, err1 = flua_rt.load_bc(vm, "BADMAGIC", "bad.lua")
    local ok2, err2 = flua_rt.load_bc(999999, "BADMAGIC", "bad.lua")
    flua_rt.destroy_vm(vm)
    flua_rt.destroy_vm(999999)
    if (not ok1) and err1 ~= nil and (not ok2) and err2 ~= nil then
        return 1
    end
    return 0
end
)LUA",
                  cfg);
    int64_t ok = 0;
    Call(s, JIT_INTERP, "rt_bc_test.run_bad_bc", ok);
    EXPECT_EQ(ok, 1);
}

TEST(runtime, flua_rt_lifecycle_all_exit_and_error_modes) {
    FakeluaStateGuard host;
    State *s = host.GetState();
    runtime::RegisterSelfhostRuntimeApi(s);

    const std::string bc_init_0 = MakeReturnIntProtoBlob("main.init", 0);
    const std::string bc_init_5 = MakeReturnIntProtoBlob("main.init", 5);
    const std::string bc_init_err = MakeThrowBlob("main.init");
    const std::string bc_init_args = MakeCallNativeBlob("main.init", "flua.args", 0, 0, 0);
    const std::string bc_upd_exit7 = MakeCallNativeBlob("main.update", "flua.set_exit", 1, 7, 0);
    const std::string bc_upd_ret3 = MakeReturnIntProtoBlob("main.update", 3);
    const std::string bc_upd_err = MakeThrowBlob("main.update");
    const std::string bc_fini_0 = MakeReturnIntProtoBlob("main.fini", 0);
    const std::string bc_fini_err = MakeThrowBlob("main.fini");

    auto load_and_run = [&](const std::vector<std::string> &blobs, bool once) -> int64_t {
        CVar args_tbl = table::TableHelper::CreateTable(s);
        table::TableHelper::SetTableInt(s, args_tbl, 1, inter::NativeToFakeluaString(s, "cli_arg"));
        CVar create_args[] = {inter::NativeToFakeluaInt(s, 4), args_tbl};
        const int64_t vm = inter::CVarToInteger(CallByNameArgs(s, JIT_INTERP, "flua_rt.create_vm", 2, create_args));
        for (const auto &b: blobs) {
            CVar largs[] = {inter::NativeToFakeluaInt(s, vm), inter::NativeToFakeluaString(s, b), inter::NativeToFakeluaString(s, "m.lua")};
            (void) CallByNameArgs(s, JIT_INTERP, "flua_rt.load_bc", 3, largs);
        }
        CVar rargs[] = {inter::NativeToFakeluaInt(s, vm), inter::NativeToFakeluaInt(s, static_cast<int>(JIT_INTERP)), inter::NativeToFakeluaBool(s, once)};
        const int64_t rc = inter::CVarToInteger(CallByNameArgs(s, JIT_INTERP, "flua_rt.run_lifecycle", 3, rargs));
        CVar dargs[] = {inter::NativeToFakeluaInt(s, vm)};
        (void) CallByNameArgs(s, JIT_INTERP, "flua_rt.destroy_vm", 1, dargs);
        return rc;
    };

    // Missing entries
    EXPECT_EQ(load_and_run({}, true), 1);                        // missing main.init
    EXPECT_EQ(load_and_run({bc_init_0}, false), 1);              // missing main.update in loop mode
    EXPECT_EQ(load_and_run({bc_init_0}, true), 1);               // missing main.fini in once mode
    // Once mode: init=0 + fini=0
    EXPECT_EQ(load_and_run({bc_init_args, bc_fini_0}, true), 0);
    // Init returns non-zero
    EXPECT_EQ(load_and_run({bc_init_5, bc_fini_0}, true), 5);
    // Init throws
    EXPECT_EQ(load_and_run({bc_init_err, bc_fini_0}, true), 1);
    // Loop mode: update calls flua.set_exit(7)
    EXPECT_EQ(load_and_run({bc_init_0, bc_upd_exit7, bc_fini_0}, false), 7);
    // Loop mode: update returns non-zero (3)
    EXPECT_EQ(load_and_run({bc_init_0, bc_upd_ret3, bc_fini_0}, false), 3);
    // Loop mode: update throws
    EXPECT_EQ(load_and_run({bc_init_0, bc_upd_err, bc_fini_0}, false), 1);
    // Fini throws
    EXPECT_EQ(load_and_run({bc_init_0, bc_fini_err}, true), 1);
}

#if !defined(__EMSCRIPTEN__)
TEST(runtime, flua_rt_load_tcc_and_gcc_modules_and_errors) {
    FakeluaStateGuard host;
    State *s = host.GetState();
    runtime::RegisterSelfhostRuntimeApi(s);

    const std::string valid_c = R"C(
typedef struct { int type_; union { long long i; double f; void *p; } data_; } CVar;
typedef struct { const char *lua_name; const void *addr; int params_count; int is_vararg; } FlAotFunction;
static CVar fn_init(void *cl) { (void)cl; CVar r; r.type_ = 2; r.data_.i = 0; return r; }
static CVar fn_fini(void *cl) { (void)cl; CVar r; r.type_ = 2; r.data_.i = 0; return r; }
static CVar fn_anon(void *cl) { (void)cl; CVar r; r.type_ = 2; r.data_.i = 1; return r; }
static CVar fn_mod_init(void *cl) { (void)cl; CVar r; r.type_ = 0; r.data_.i = 0; return r; }
void *__fakelua_bind(void *a, void *b, void *c, const char *d, void *e, void *f, const void *g, void *h, int *i, const void *j) {
    (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j;
    return (void *)0;
}
const FlAotFunction __fakelua_aot_manifest[] = {
    {"main.init", (const void *)&fn_init, 0, 0},
    {"main.fini", (const void *)&fn_fini, 0, 0},
    {"__fl_func_0", (const void *)&fn_anon, 0, 0},
    {"__fakelua_init", (const void *)&fn_mod_init, 0, 0},
};
const unsigned int __fakelua_aot_manifest_count = 4;
)C";
    const std::string no_manifest_c = "int dummy_sym(void) { return 1; }\n";
    const std::string broken_c = "int broken( { ;;;\n";

    CVar empty_tbl = table::TableHelper::CreateTable(s);
    CVar cargs[] = {inter::NativeToFakeluaInt(s, 4), empty_tbl};
    const int64_t vm = inter::CVarToInteger(CallByNameArgs(s, JIT_INTERP, "flua_rt.create_vm", 2, cargs));

    auto call_load = [&](const char *fn, const std::string &code, bool dbg) -> bool {
        CVar args[] = {
            inter::NativeToFakeluaInt(s, vm),
            inter::NativeToFakeluaString(s, code),
            inter::NativeToFakeluaString(s, "mod'quote.lua"),
            inter::NativeToFakeluaBool(s, dbg),
        };
        CVar res = CallByNameArgs(s, JIT_INTERP, fn, 4, args);
        return inter::CVarToBool(inter::GetMultiCVarElement(res, 0), false);
    };

    // TCC: success + compile error + missing manifest
    EXPECT_TRUE(call_load("flua_rt.load_tcc", valid_c, true));
    EXPECT_FALSE(call_load("flua_rt.load_tcc", broken_c, false));
    EXPECT_FALSE(call_load("flua_rt.load_tcc", no_manifest_c, false));
    CVar run_tcc[] = {inter::NativeToFakeluaInt(s, vm), inter::NativeToFakeluaInt(s, static_cast<int>(JIT_TCC)), inter::NativeToFakeluaBool(s, true)};
    EXPECT_EQ(inter::CVarToInteger(CallByNameArgs(s, JIT_INTERP, "flua_rt.run_lifecycle", 3, run_tcc)), 0);

    // GCC: success (debug & release) + compile error + missing manifest
    EXPECT_TRUE(call_load("flua_rt.load_gcc", valid_c, true));
    EXPECT_TRUE(call_load("flua_rt.load_gcc", valid_c, false));
    EXPECT_FALSE(call_load("flua_rt.load_gcc", broken_c, false));
    EXPECT_FALSE(call_load("flua_rt.load_gcc", no_manifest_c, false));
    CVar run_gcc[] = {inter::NativeToFakeluaInt(s, vm), inter::NativeToFakeluaInt(s, static_cast<int>(JIT_GCC)), inter::NativeToFakeluaBool(s, true)};
    EXPECT_EQ(inter::CVarToInteger(CallByNameArgs(s, JIT_INTERP, "flua_rt.run_lifecycle", 3, run_gcc)), 0);

    CVar dargs[] = {inter::NativeToFakeluaInt(s, vm)};
    (void) CallByNameArgs(s, JIT_INTERP, "flua_rt.destroy_vm", 1, dargs);
}
#endif

TEST(runtime, interpreter_string_and_table_method_calls_tail_and_multi) {
    FakeluaStateGuard guard;
    State *s = guard.GetState();
    CompileConfig cfg;
    cfg.disable_jit[JIT_TCC] = true;
    cfg.disable_jit[JIT_GCC] = true;
    CompileString(s, R"LUA(
package "InterpMethod"
local function pair()
    return 10, 20
end
function combine_multi()
    return 1, 2, pair()
end
function test_combine_sum()
    local a, b, c, d = combine_multi()
    return a + b + c + d
end
function test_str_method_tail()
    local str = "abc"
    return str:upper()
end
function test_table_method_same_name_as_string()
    local obj = {}
    obj.base = 5
    obj.upper = function(self, x, y)
        return self.base + x + y
    end
    obj.sub = function(self, ...)
        local a, b = ...
        return self.base + a + b
    end
    local v1 = obj:upper(pair())
    local v2 = obj:sub(pair())
    return v1 + v2
end
function test_table_method_tail()
    local obj = {}
    obj.base = 7
    obj.upper = function(self, x)
        return self.base + x
    end
    return obj:upper(3)
end
function test_table_method_non_function_error()
    local obj = {}
    obj.upper = 123
    return obj:upper()
end

)LUA",
                  cfg);

    int64_t r = 0;
    Call(s, JIT_INTERP, "InterpMethod.test_combine_sum", r);
    EXPECT_EQ(r, 33);

    std::string sr;
    Call(s, JIT_INTERP, "InterpMethod.test_str_method_tail", sr);
    EXPECT_EQ(sr, "ABC");

    Call(s, JIT_INTERP, "InterpMethod.test_table_method_same_name_as_string", r);
    EXPECT_EQ(r, 70);

    Call(s, JIT_INTERP, "InterpMethod.test_table_method_tail", r);
    EXPECT_EQ(r, 10);

    EXPECT_THROW(Call(s, JIT_INTERP, "InterpMethod.test_table_method_non_function_error", r), std::exception);

}

TEST(runtime, interpreter_boxed_upvalue_multi_return_and_named_call) {
    FakeluaStateGuard state;
    CompileString(state.GetState(), R"(
        package "main"
        function interp_pair(a, b)
            return a + b, a * b
        end
        function interp_boxed_multi(x)
            local captured = x
            local function bump()
                captured = captured + 1
                return captured
            end
            bump()
            return captured, interp_pair(captured, 3)
        end
        function interp_named_caller()
            local a, b, c = interp_boxed_multi(4)
            local p1, p2 = interp_pair(a, b)
            return a + b + c + p1 + p2
        end
    )", {});
    int64_t r = 0;
    Call(state.GetState(), JIT_INTERP, "interp_named_caller", r);
    EXPECT_EQ(r, 81);
}

TEST(runtime, interpreter_closure_capturing_more_than_sixteen_upvalues) {
    FakeluaStateGuard state;
    State *s = state.GetState();
    CompileConfig config;
    DisableAllJit(config);
    config.disable_jit[JIT_INTERP] = false;
    std::string src = "package \"main\"\nfunction many_upvalues()\n";
    std::string sum;
    for (int i = 1; i <= 20; ++i) {
        src += "    local v" + std::to_string(i) + " = " + std::to_string(i) + "\n";
        sum += (i > 1 ? " + " : "") + std::string("v") + std::to_string(i);
    }
    src += "    local function inner() return " + sum + " end\n    return inner()\nend\n";
    CompileString(s, src, config);
    int64_t r = 0;
    Call(s, JIT_INTERP, "many_upvalues", r);
    EXPECT_EQ(r, 210);
}
