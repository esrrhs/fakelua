#include <gtest/gtest.h>

#include "fakelua.h"
#include "state/state.h"
#include "test_jit.h"

using namespace fakelua;

TEST(test_os, test_os_clock) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./os/test_os_clock.lua", config);
        double res = 0;
        Call(s, jit_type, "test_os_clock", res);
        EXPECT_NEAR(res, 6000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_os, test_os_date) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./os/test_os_date.lua", config);
        double res = 0;
        Call(s, jit_type, "test_os_date", res);
        EXPECT_NEAR(res, 6000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_os, test_os_difftime) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./os/test_os_difftime.lua", config);
        double res = 0;
        Call(s, jit_type, "test_os_difftime", res);
        EXPECT_NEAR(res, 6000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_os, test_os_execute) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./os/test_os_execute.lua", config);
        double res = 0;
        Call(s, jit_type, "test_os_execute", res);
        EXPECT_NEAR(res, 6000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_os, test_os_date_table) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./os/test_os_date_table.lua", config);
        double res = 0;
        Call(s, jit_type, "test_os_date_table", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_os, test_os_execute_triple) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./os/test_os_execute_triple.lua", config);
        double res = 0;
        Call(s, jit_type, "test_os_execute_triple", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_os, test_os_getenv) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./os/test_os_getenv.lua", config);
        double res = 0;
        Call(s, jit_type, "test_os_getenv", res);
        EXPECT_NEAR(res, 6000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_os, test_os_time) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./os/test_os_time.lua", config);
        double res = 0;
        Call(s, jit_type, "test_os_time", res);
        EXPECT_NEAR(res, 6000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_os, test_os_tmpname) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./os/test_os_tmpname.lua", config);
        double res = 0;
        Call(s, jit_type, "test_os_tmpname", res);
        EXPECT_NEAR(res, 6000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_os, test_os_remove_rename) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./os/test_os_remove_rename.lua", config);
        double res = 0;
        Call(s, jit_type, "test_os_remove_rename", res);
        EXPECT_NEAR(res, 6000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_os, test_os_setlocale) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./os/test_os_setlocale.lua", config);
        double res = 0;
        Call(s, jit_type, "test_os_setlocale", res);
        EXPECT_NEAR(res, 6000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_os, test_os_exit) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./os/test_os_exit.lua", config);
        double res = 0;
        Call(s, jit_type, "test_os_exit", res);
        EXPECT_NEAR(res, 6000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_os, test_os_date_format) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./os/test_os_date_format.lua", config);
        double res = 0;
        Call(s, jit_type, "test_os_date_format", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_os, test_os_time_boundary) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./os/test_os_time_boundary.lua", config);
        double res = 0;
        Call(s, jit_type, "test_os_time_boundary", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_os, test_os_date_utc) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./os/test_os_date_utc.lua", config);
        double res = 0;
        Call(s, jit_type, "test_os_date_utc", res);
        EXPECT_NEAR(res, 5000, 0.5);

        res = 0;
        Call(s, jit_type, "test_os_date_numeric_ts", res);
        EXPECT_NEAR(res, 5000, 0.5);

        res = 0;
        Call(s, jit_type, "test_os_date_string_ts", res);
        EXPECT_NEAR(res, 5000, 0.5);

        res = 0;
        Call(s, jit_type, "test_os_date_table_utc", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_os, test_os_setlocale_extended) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./os/test_os_date_utc.lua", config);
        double res = 0;
        Call(s, jit_type, "test_os_setlocale_query", res);
        EXPECT_NEAR(res, 5000, 0.5);

        res = 0;
        Call(s, jit_type, "test_os_setlocale_category", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_os, test_os_execute_empty) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./os/test_os_execute_empty.lua", config);
        double res = 0;
        Call(s, jit_type, "test_os_execute_empty", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_os, test_os_boundary) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./os/test_os_boundary.lua", config);
        double res = 0;
        Call(s, jit_type, "test_os_boundary", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_os, test_os_boundary_error) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    CompileFile(s, "./os/test_os_boundary_error.lua", config);

    // TCC 代码页没有 DWARF 展开表，C++ 异常无法穿过；CallThrow 跑 ExceptionJitTypes()
    {
        double res = 0;
        CallThrow(s, "test_os_boundary_error", res);
    }
    {
        double res = 0;
        CallThrow(s, "test_os_boundary_error2", res);
    }
    {
        double res = 0;
        CallThrow(s, "test_os_boundary_error3", res);
    }

    FakeluaDeleteState(s);
}

TEST(test_os, test_os_error_paths) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    CompileFile(s, "./os/test_os_error_paths.lua", config);

    // TCC 代码页没有 DWARF 展开表，C++ 异常无法穿过；CallThrow 跑 ExceptionJitTypes()
    double res = 0;
    CallThrow(s, "test_os_difftime_bad_arg", res);
    CallThrow(s, "test_os_execute_bad_arg", res);
    CallThrow(s, "test_os_exit_bad_arg", res);
    CallThrow(s, "test_os_exit_nan", res);
    CallThrow(s, "test_os_getenv_bad_arg", res);
    CallThrow(s, "test_os_remove_bad_arg", res);
    CallThrow(s, "test_os_rename_bad_arg", res);
    CallThrow(s, "test_os_setlocale_bad_arg", res);
    CallThrow(s, "test_os_setlocale_nil_bad_category", res);
    CallThrow(s, "test_os_setlocale_empty_bad_category", res);

    FakeluaDeleteState(s);
}

TEST(test_os, test_os_setlocale_nil_and_empty) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./os/test_os_setlocale.lua", config);

    for (auto jit_type: AllJitTypes()) {
        int64_t res = 0;
        Call(s, jit_type, "test_os_setlocale_nil_query", res);
        EXPECT_EQ(res, 5000);

        res = 0;
        Call(s, jit_type, "test_os_setlocale_empty_env", res);
        EXPECT_EQ(res, 5000);
    }

    FakeluaDeleteState(s);
}

TEST(test_os, test_os_program_args) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    s->SetProgramArgs({"alpha", "beta", "gamma"});
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./os/test_os_program_args.lua", config);
        double res = 0;
        Call(s, jit_type, "test_os_program_args", res);
        EXPECT_NEAR(res, 7000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_os, test_os_filesystem) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./os/test_os_filesystem.lua", config);
    int64_t ret = 0;
    CallAll(s, "test_os_filesystem", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

#if !defined(_WIN32)
TEST(test_os, execute_reports_shell_termination_signal) {
    FakeluaStateGuard state;
    CompileString(state.GetState(), ReadLuaSource("./os/test_os_shell_signal_status.lua"),
                  {});
    for (auto backend: AllJitTypes()) {
        int64_t result = 0;
        Call(state.GetState(), backend, "test_shell_signal_status", result);
        EXPECT_EQ(result, 1);
    }
}
#endif

TEST(test_os, tmpname_returns_unique_usable_paths) {
    FakeluaStateGuard guard;
    State *s = guard.GetState();
    CompileString(s, ReadLuaSource("./os/test_os_tmpname_unique.lua"),
                  {});
    int64_t r = 0;
    CallAll(s, "OsTmp.test_tmpname", r);
    EXPECT_EQ(r, 1);
}

TEST(test_os, empty_names_nonnumeric_format_strings_and_unsettable_locale) {
    FakeluaStateGuard state;
    CompileString(state.GetState(), ReadLuaSource("./os/test_os_empty_and_format_edges.lua"),
                  {});
    int64_t result = 0;
    CallAll(state.GetState(), "test_os_empty_and_format_edges", result);
    EXPECT_EQ(result, 1);
}

TEST(test_os, date_rejects_invalid_specifier_and_oob_timestamp) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./os/test_os_date_validation.lua", config);
    int64_t ret = 0;
    CallAll(s, "test_os_date_validation", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}
