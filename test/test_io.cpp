#include "jit/vm.h"
#include "native/object/native_object.h"
#include "state/state.h"
#include <gtest/gtest.h>

#include "fakelua.h"
#include "test_jit.h"

using namespace fakelua;

TEST(test_io, test_io_open_close) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./io/test_io_open_close.lua", config);
        double res = 0;
        Call(s, jit_type, "test_io_open_close", res);
        EXPECT_NEAR(res, 6000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_io, test_io_read_write) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./io/test_io_read_write.lua", config);
        double res = 0;
        Call(s, jit_type, "test_io_read_write", res);
        EXPECT_NEAR(res, 6000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_io, test_io_seek) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./io/test_io_seek.lua", config);
        double res = 0;
        Call(s, jit_type, "test_io_seek", res);
        EXPECT_NEAR(res, 6000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_io, test_io_type) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./io/test_io_type.lua", config);
        double res = 0;
        Call(s, jit_type, "test_io_type", res);
        EXPECT_NEAR(res, 6000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_io, test_io_tmpfile) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./io/test_io_tmpfile.lua", config);
        double res = 0;
        Call(s, jit_type, "test_io_tmpfile", res);
        EXPECT_NEAR(res, 6000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_io, test_io_popen) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./io/test_io_popen.lua", config);
        double res = 0;
        Call(s, jit_type, "test_io_popen", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_io, test_io_file_lines) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./io/test_io_file_lines.lua", config);
        double res = 0;
        Call(s, jit_type, "test_io_file_lines", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_io, test_lines_after_close) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./io/test_io_file_lines.lua", config);
        double res = 0;
        Call(s, jit_type, "test_lines_after_close", res);
        EXPECT_NEAR(res, 6000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_io, test_io_long_line) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./io/test_io_long_line.lua", config);
        double res = 0;
        Call(s, jit_type, "test_io_long_line", res);
        EXPECT_NEAR(res, 6000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_io, test_io_read_multi) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./io/test_io_read_multi.lua", config);
        double res = 0;
        Call(s, jit_type, "test_io_read_multi", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_io, test_file_setvbuf) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./io/test_file_setvbuf.lua", config);
        double res = 0;
        Call(s, jit_type, "test_file_setvbuf", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_io, test_io_flush) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./io/test_io_flush.lua", config);
        double res = 0;
        Call(s, jit_type, "test_io_flush", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_io, std_handles_are_file_objects_not_functions) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./io/test_io_std_handles.lua", config);
        double res = 0;
        Call(s, jit_type, "test_io_std_handles", res);
        EXPECT_NEAR(res, 5000, 0.5) << JitTypeName(jit_type);
    }

    FakeluaDeleteState(s);
}

TEST(test_io, test_io_input_output) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./io/test_io_input_output.lua", config);
        double res = 0;
        Call(s, jit_type, "test_io_input_output", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_io, stdin_survives_other_state) {
    CompileConfig config;
    State *a = FakeluaNewState();
    State *b = FakeluaNewState();
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);
    CompileFile(a, "./io/test_io_input_output.lua", config);
    CompileFile(b, "./io/test_io_input_output.lua", config);
    double res = 0;
    CallAll(a, "test_io_input_output", res);
    EXPECT_NEAR(res, 5000, 0.5);
    FakeluaDeleteState(a);
    res = 0;
    CallAll(b, "test_io_input_output", res);
    EXPECT_NEAR(res, 5000, 0.5);
    FakeluaDeleteState(b);
}

TEST(test_io, test_io_lines_boundary) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./io/test_io_lines_boundary.lua", config);
        double res = 0;
        Call(s, jit_type, "test_io_lines_boundary", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_io, test_io_boundary) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    for (auto jit_type: AllJitTypes()) {
        CompileFile(s, "./io/test_io_boundary.lua", config);
        double res = 0;
        Call(s, jit_type, "test_io_boundary", res);
        EXPECT_NEAR(res, 5000, 0.5);
    }

    FakeluaDeleteState(s);
}

TEST(test_io, test_io_boundary_error) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    CompileFile(s, "./io/test_io_boundary_error.lua", config);

    // TCC 是 C 编译器，不支持 C++ 异常传播，只测试 GCC 后端
    double res = 0;
    CallThrow(s, "test_io_boundary_error", res);

    FakeluaDeleteState(s);
}

TEST(test_io, test_io_error_paths) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;

    CompileFile(s, "./io/test_io_error_paths.lua", config);

    // TCC 是 C 编译器，不支持 C++ 异常传播，只测试 GCC 后端
    double res = 0;
    CallThrow(s, "test_io_close_bad_arg", res);
    CallThrow(s, "test_file_read_bad_arg", res);
    CallThrow(s, "test_file_write_bad_arg", res);
    CallThrow(s, "test_file_setvbuf_bad_mode", res);
    CallThrow(s, "test_file_setvbuf_size_too_large", res);
    CallThrow(s, "test_io_open_bad_arg", res);
    CallThrow(s, "test_io_open_bad_mode", res);
    CallThrow(s, "test_io_popen_bad_arg", res);

    FakeluaDeleteState(s);
}

TEST(test_io, delete_state_without_close) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileString(s, R"(
function test_io_delete_state_without_close()
    local f = io.tmpfile()
    if f == nil then return 0 end
    f:write("hello")
    return 6000
end
)",
                  config);
    double res = 0;
    CallAll(s, "test_io_delete_state_without_close", res);
    EXPECT_NEAR(res, 6000, 0.5);
    FakeluaDeleteState(s);
}

// IO edge case tests
TEST(test_io, io_open_read) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_edge.lua", config);
    int64_t ret = 0;
    CallAll(s, "IoTest.test_io_open_read", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, io_open_write) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_edge.lua", config);
    int64_t ret = 0;
    CallAll(s, "IoTest.test_io_open_write", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, io_open_append) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_edge.lua", config);
    int64_t ret = 0;
    CallAll(s, "IoTest.test_io_open_append", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, io_read_formats) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_edge.lua", config);
    int64_t ret = 0;
    CallAll(s, "IoTest.test_io_read_formats", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, io_write_multi) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_edge.lua", config);
    int64_t ret = 0;
    CallAll(s, "IoTest.test_io_write_multi", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, io_flush) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_edge.lua", config);
    int64_t ret = 0;
    CallAll(s, "IoTest.test_io_flush", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, io_type) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_edge.lua", config);
    int64_t ret = 0;
    CallAll(s, "IoTest.test_io_type", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, io_type_nil) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_edge.lua", config);
    int64_t ret = 0;
    CallAll(s, "IoTest.test_io_type_nil", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, file_read_line) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_edge.lua", config);
    int64_t ret = 0;
    CallAll(s, "IoTest.test_file_read_line", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, file_read_all) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_edge.lua", config);
    int64_t ret = 0;
    CallAll(s, "IoTest.test_file_read_all", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, file_seek) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_edge.lua", config);
    int64_t ret = 0;
    CallAll(s, "IoTest.test_file_seek", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, file_lines) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_edge.lua", config);
    int64_t ret = 0;
    CallAll(s, "IoTest.test_file_lines", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, io_tmpfile) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_edge.lua", config);
    int64_t ret = 0;
    CallAll(s, "IoTest.test_io_tmpfile", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, io_close) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_edge.lua", config);
    int64_t ret = 0;
    CallAll(s, "IoTest.test_io_close", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, io_open_nonexistent) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_edge.lua", config);
    int64_t ret = 0;
    CallAll(s, "IoTest.test_io_open_nonexistent", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

// Extra IO edge case tests
TEST(test_io, file_setvbuf_no) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_file_setvbuf_cases.lua", config);
    int64_t ret = 0;
    CallAll(s, "FileSetvbufCases.test_file_setvbuf_no", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, file_setvbuf_full) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_file_setvbuf_cases.lua", config);
    int64_t ret = 0;
    CallAll(s, "FileSetvbufCases.test_file_setvbuf_full", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, file_setvbuf_line) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_file_setvbuf_cases.lua", config);
    int64_t ret = 0;
    CallAll(s, "FileSetvbufCases.test_file_setvbuf_line", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, extra_file_read_all) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_file_read.lua", config);
    int64_t ret = 0;
    CallAll(s, "FileRead.test_file_read_all", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, extra_file_read_line) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_file_read.lua", config);
    int64_t ret = 0;
    CallAll(s, "FileRead.test_file_read_line", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, file_read_line_keep) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_file_read.lua", config);
    int64_t ret = 0;
    CallAll(s, "FileRead.test_file_read_line_keep", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, file_read_number) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_file_read.lua", config);
    int64_t ret = 0;
    CallAll(s, "FileRead.test_file_read_number", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, file_read_bytes) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_file_read.lua", config);
    int64_t ret = 0;
    CallAll(s, "FileRead.test_file_read_bytes", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, file_read_zero) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_file_read.lua", config);
    int64_t ret = 0;
    CallAll(s, "FileRead.test_file_read_zero", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, file_seek_set) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_file_seek.lua", config);
    int64_t ret = 0;
    CallAll(s, "FileSeek.test_file_seek_set", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, file_seek_end) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_file_seek.lua", config);
    int64_t ret = 0;
    CallAll(s, "FileSeek.test_file_seek_end", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, file_seek_cur) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_file_seek.lua", config);
    int64_t ret = 0;
    CallAll(s, "FileSeek.test_file_seek_cur", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, file_write_multi) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_file_write.lua", config);
    int64_t ret = 0;
    CallAll(s, "FileWrite.test_file_write_multi", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, file_flush) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_file_flush.lua", config);
    int64_t ret = 0;
    CallAll(s, "FileFlush.test_file_flush", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, io_type_file) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_type_cases.lua", config);
    int64_t ret = 0;
    CallAll(s, "IoTypeCases.test_io_type_file", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, io_type_closed_file) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_type_cases.lua", config);
    int64_t ret = 0;
    CallAll(s, "IoTypeCases.test_io_type_closed_file", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, io_type_not_file) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_type_cases.lua", config);
    int64_t ret = 0;
    CallAll(s, "IoTypeCases.test_io_type_not_file", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, extra_io_type_nil) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_type_cases.lua", config);
    int64_t ret = 0;
    CallAll(s, "IoTypeCases.test_io_type_nil", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, io_flush_basic) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_flush_cases.lua", config);
    int64_t ret = 0;
    CallAll(s, "IoFlushCases.test_io_flush", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, io_tmpfile_basic) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_tmpfile_cases.lua", config);
    int64_t ret = 0;
    CallAll(s, "IoTmpfileCases.test_io_tmpfile", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, io_output_input) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_output_input.lua", config);
    int64_t ret = 0;
    CallAll(s, "IoOutputInput.test_io_output_input", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, io_close_default) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_close.lua", config);
    int64_t ret = 0;
    CallAll(s, "IoClose.test_io_close_default", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, io_close_file) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_close.lua", config);
    int64_t ret = 0;
    CallAll(s, "IoClose.test_io_close_file", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, file_read_multi_format) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_file_read.lua", config);
    int64_t ret = 0;
    CallAll(s, "FileRead.test_file_read_multi_format", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, extra_file_lines) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_file_lines.lua", config);
    int64_t ret = 0;
    CallAll(s, "FileLines.test_file_lines", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, io_lines_filename) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_lines.lua", config);
    int64_t ret = 0;
    CallAll(s, "IoLines.test_io_lines_filename", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, io_lines_no_file) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_lines.lua", config);
    int64_t ret = 0;
    CallAll(s, "IoLines.test_io_lines_no_file", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, io_popen_read) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_popen_cases.lua", config);
    int64_t ret = 0;
    CallAll(s, "IoPopenCases.test_io_popen_read", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, io_popen_write) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_popen_cases.lua", config);
    int64_t ret = 0;
    CallAll(s, "IoPopenCases.test_io_popen_write", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, io_open_no_file) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_open.lua", config);
    int64_t ret = 0;
    CallAll(s, "IoOpen.test_io_open_no_file", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, io_open_empty_name) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_open.lua", config);
    int64_t ret = 0;
    CallAll(s, "IoOpen.test_io_open_empty_name", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, file_write_returns_self) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_file_write.lua", config);
    int64_t ret = 0;
    CallAll(s, "FileWrite.test_file_write_returns_self", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, file_seek_invalid_whence) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_file_seek.lua", config);
    int64_t ret = 0;
    // TCC 是 C 编译器，不支持 C++ 异常传播，只测试 GCC 后端
    CallAll(s, "FileSeek.test_file_seek_invalid_whence", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

// IO file operations tests (GCC backend for coverage)
TEST(test_io, file_read_bytes_gcc) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_file_ops.lua", config);
    int64_t ret = 0;
    CallAll(s, "IoFileOps.test_file_read_bytes", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, file_read_zero_bytes_gcc) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_file_ops.lua", config);
    int64_t ret = 0;
    CallAll(s, "IoFileOps.test_file_read_zero_bytes", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, file_setvbuf_no_gcc) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_file_ops.lua", config);
    int64_t ret = 0;
    CallAll(s, "IoFileOps.test_file_setvbuf_no", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, file_setvbuf_full_gcc) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_file_ops.lua", config);
    int64_t ret = 0;
    CallAll(s, "IoFileOps.test_file_setvbuf_full", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, file_setvbuf_line_gcc) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_file_ops.lua", config);
    int64_t ret = 0;
    CallAll(s, "IoFileOps.test_file_setvbuf_line", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, file_seek_set_gcc) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_file_ops.lua", config);
    int64_t ret = 0;
    CallAll(s, "IoFileOps.test_file_seek_set", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, file_seek_end_gcc) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_file_ops.lua", config);
    int64_t ret = 0;
    CallAll(s, "IoFileOps.test_file_seek_end", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, file_seek_cur_gcc) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_file_ops.lua", config);
    int64_t ret = 0;
    CallAll(s, "IoFileOps.test_file_seek_cur", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, file_flush_gcc) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_file_ops.lua", config);
    int64_t ret = 0;
    CallAll(s, "IoFileOps.test_file_flush", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, file_lines_gcc) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_file_ops.lua", config);
    int64_t ret = 0;
    CallAll(s, "IoFileOps.test_file_lines", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, io_popen_gcc) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_file_ops.lua", config);
    int64_t ret = 0;
    CallAll(s, "IoFileOps.test_io_popen", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, io_tmpfile_gcc) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_file_ops.lua", config);
    int64_t ret = 0;
    CallAll(s, "IoFileOps.test_io_tmpfile", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, io_type_gcc) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_file_ops.lua", config);
    int64_t ret = 0;
    CallAll(s, "IoFileOps.test_io_type", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, io_close_gcc) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_file_ops.lua", config);
    int64_t ret = 0;
    CallAll(s, "IoFileOps.test_io_close", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, io_flush_gcc) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_file_ops.lua", config);
    int64_t ret = 0;
    CallAll(s, "IoFileOps.test_io_flush", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, closed_default_read) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_closed_default.lua", config);
    int64_t ret = 0;
    CallThrow(s, "test_io_closed_default_read", ret);
    FakeluaDeleteState(s);
}

TEST(test_io, closed_default_write) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_closed_default.lua", config);
    int64_t ret = 0;
    CallThrow(s, "test_io_closed_default_write", ret);
    FakeluaDeleteState(s);
}

TEST(test_io, file_read_multi_nil_count) {
    State *s = FakeluaNewState();
    ASSERT_NE(s, nullptr);
    CompileConfig config;
    CompileFile(s, "./io/test_io_closed_default.lua", config);
    int64_t ret = 0;
    CallAll(s, "test_file_read_multi_nil_count", ret);
    EXPECT_EQ(ret, 1);
    FakeluaDeleteState(s);
}

TEST(test_io, numeric_read_formats_default_input_and_current_lines) {
    FakeluaStateGuard state;
    CompileFile(state.GetState(), "./io/test_io_numeric_read_contracts.lua", {});
    for (auto backend: AllJitTypes()) {
        int64_t result = 0;
        Call(state.GetState(), backend, "test_numeric_read_contracts", result);
        EXPECT_EQ(result, 1) << JitTypeName(backend);
    }
}

TEST(test_io, iterator_after_group_destruction_and_standard_handle_close_contracts) {
    FakeluaStateGuard state;
    CompileString(state.GetState(), R"(
        function io_iterator_factory()
            local file = io.tmpfile()
            assert(file:write("line\n"))
            assert(file:seek("set", -1) == nil)
            file:seek("set", 0)
            io.input(file)
            return file, file:lines()
        end
        function io_standard_close_contracts()
            assert(io.stdin:close() and io.stdout:close() and io.stderr:close())
            assert(not pcall(function() return io.read("invalid-format") end))
            local pending = io.popen("echo io_lifecycle", "r")
            assert(pending ~= nil)
            return 1
        end
    )",
                  {});
    CVar result = CallByNameArgs(state.GetState(), JIT_INTERP, "io_iterator_factory", 0, nullptr);
    CVar file = inter::GetMultiCVarElement(result, 0);
    CVar iterator = inter::GetMultiCVarElement(result, 1);
    auto *object = NativeObject::Unwrap(file);
    ASSERT_NE(object, nullptr);
    ASSERT_EQ(iterator.type_, static_cast<int>(VarType::Closure));
    EXPECT_EQ(state.GetState()->GetNativeObjectManager().DestroyGroup(object->GetGroupId()), 1u);
    EXPECT_EQ(inter::DispatchCallClosure(state.GetState(), iterator.data_.cl, nullptr, 0, JIT_GCC).type_, static_cast<int>(VarType::Nil));
    int64_t success = 0;
    Call(state.GetState(), JIT_INTERP, "io_standard_close_contracts", success);
    EXPECT_EQ(success, 1);
}


#if !defined(_WIN32)
TEST(test_io, popen_rejects_invalid_mode_without_spawning) {
    FakeluaStateGuard state;
    CompileString(state.GetState(), R"(
        function invalid_pipe_mode_contract()
            local file, message = io.popen("unused_command", "invalid-mode")
            assert(file == nil and type(message) == "string" and #message > 0)
            return 1
        end
    )",
                  {});
    int64_t result = 0;
    CallAll(state.GetState(), "invalid_pipe_mode_contract", result);
    EXPECT_EQ(result, 1);
}
#endif

TEST(test_io, file_read_numeric_byte_counts_and_limits) {
    FakeluaStateGuard guard;
    State *s = guard.GetState();
    CompileString(s, R"LUA(
package "IoReadNum"
function test_numeric_reads()
    local path = os.tmpname()
    local wf = io.open(path, "wb")
    wf:write("abcdef")
    wf:close()

    local rf = io.open(path, "rb")
    local z1 = rf:read(0)
    local p1 = rf:read(3)
    local p2 = rf:read(10)
    local eof_z = rf:read(0)
    local eof_n = rf:read(4)
    local ok_neg = pcall(function() return rf:read(-1) end)
    local ok_big = pcall(function() return rf:read(100000000) end)
    rf:close()
    os.remove(path)

    if z1 ~= "" then return -1 end
    if p1 ~= "abc" then return -2 end
    if not ok_neg and ok_big then return -3 end
    if p2 ~= "def" then return -4 end
    if eof_z ~= nil then return -5 end
    if eof_n ~= nil then return -6 end
    if ok_big then return -7 end
    return 1
end
)LUA",
                  {});
    int64_t r = 0;
    CallAll(s, "IoReadNum.test_numeric_reads", r);
    EXPECT_EQ(r, 1);
}

TEST(test_io, multi_format_numeric_reads) {
    FakeluaStateGuard state;
    CompileString(state.GetState(), R"(
        package "main"
        function test_multi_num_read()
            local path = os.tmpname()
            local w = io.open(path, "wb")
            w:write("0123456789")
            w:close()

            local r = io.open(path, "rb")
            local e0, s1, s2, eof_n = r:read(0, 4, 6, 5)
            local eof_z = r:read(0)
            r:close()

            local r2 = io.open(path, "rb")
            local ok_big = pcall(function() return r2:read(1, 70 * 1024 * 1024) end)
            r2:close()

            local r3 = io.open(path, "rb")
            local ok_neg = pcall(function() return r3:read(2, -5) end)
            r3:close()

            os.remove(path)
            assert(e0 == "")
            assert(s1 == "0123")
            assert(s2 == "456789")
            assert(eof_n == nil)
            assert(eof_z == nil)
            assert(ok_big == false)
            assert(ok_neg == false)
            return 1
        end
    )", {});
    int64_t r = 0;
    Call(state.GetState(), JIT_TCC, "test_multi_num_read", r);
    EXPECT_EQ(r, 1);
}

TEST(test_io, numeric_byte_counts_zero_negative_and_past_end_reads) {
    FakeluaStateGuard state;
    CompileString(state.GetState(), R"LUA(
        package "main"
        function test_io_numeric_reads()
            local path = os.tmpname()
            local f = io.open(path, "w")
            f:write("abcdef")
            f:close()
            f = io.open(path, "r")
            local a = f:read(2)
            print("IO a", a)
            local z = f:read(0)
            print("IO z", z)
            local neg = pcall(function() return f:read(-1) end)
            print("IO neg", neg)
            local fl = f:read(2.0)
            print("IO fl", fl)
            local rest = f:read(100)
            print("IO rest", rest)
            local eof = f:read(3)
            print("IO eof", eof)
            local z2 = f:read(0)
            print("IO z2", z2)
            f:close()
            os.remove(path)
            return 1
        end
    )LUA",
                  {});
    int64_t result = 0;
    CallAll(state.GetState(), "test_io_numeric_reads", result);
    EXPECT_EQ(result, 1);
}
