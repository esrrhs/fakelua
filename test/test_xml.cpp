#include "fakelua.h"
#include "test_jit.h"
#include "gtest/gtest.h"

using namespace fakelua;

TEST(test_xml, decode_element) {
    for (auto jit_type: AllJitTypes()) {
        State *s = FakeluaNewState();
        ASSERT_NE(s, nullptr);
        CompileConfig config;
        CompileFile(s, "./xml/test_xml_basic.lua", config);
        int64_t ret = 0;
        Call(s, jit_type, "XmlTest.test_decode_element", ret);
        EXPECT_EQ(ret, 1);
        FakeluaDeleteState(s);
    }
}

TEST(test_xml, decode_attribute) {
    for (auto jit_type: AllJitTypes()) {
        State *s = FakeluaNewState();
        ASSERT_NE(s, nullptr);
        CompileConfig config;
        CompileFile(s, "./xml/test_xml_basic.lua", config);
        int64_t ret = 0;
        Call(s, jit_type, "XmlTest.test_decode_attribute", ret);
        EXPECT_EQ(ret, 1);
        FakeluaDeleteState(s);
    }
}

TEST(test_xml, decode_nested) {
    for (auto jit_type: AllJitTypes()) {
        State *s = FakeluaNewState();
        ASSERT_NE(s, nullptr);
        CompileConfig config;
        CompileFile(s, "./xml/test_xml_basic.lua", config);
        int64_t ret = 0;
        Call(s, jit_type, "XmlTest.test_decode_nested", ret);
        EXPECT_EQ(ret, 1);
        FakeluaDeleteState(s);
    }
}

TEST(test_xml, decode_error) {
    for (auto jit_type: AllJitTypes()) {
        State *s = FakeluaNewState();
        ASSERT_NE(s, nullptr);
        CompileConfig config;
        CompileFile(s, "./xml/test_xml_basic.lua", config);
        int64_t ret = 0;
        Call(s, jit_type, "XmlTest.test_decode_error", ret);
        EXPECT_EQ(ret, 1);
        FakeluaDeleteState(s);
    }
}

TEST(test_xml, encode_basic) {
    for (auto jit_type: AllJitTypes()) {
        State *s = FakeluaNewState();
        ASSERT_NE(s, nullptr);
        CompileConfig config;
        CompileFile(s, "./xml/test_xml_basic.lua", config);
        int64_t ret = 0;
        Call(s, jit_type, "XmlTest.test_encode_basic", ret);
        EXPECT_EQ(ret, 1);
        FakeluaDeleteState(s);
    }
}

TEST(test_xml, roundtrip) {
    for (auto jit_type: AllJitTypes()) {
        State *s = FakeluaNewState();
        ASSERT_NE(s, nullptr);
        CompileConfig config;
        CompileFile(s, "./xml/test_xml_basic.lua", config);
        int64_t ret = 0;
        Call(s, jit_type, "XmlTest.test_roundtrip", ret);
        EXPECT_EQ(ret, 1);
        FakeluaDeleteState(s);
    }
}

TEST(test_xml, encode_multi_attrs) {
    for (auto jit_type: AllJitTypes()) {
        State *s = FakeluaNewState();
        ASSERT_NE(s, nullptr);
        CompileConfig config;
        CompileFile(s, "./xml/test_xml_basic.lua", config);
        int64_t ret = 0;
        Call(s, jit_type, "XmlTest.test_encode_multi_attrs", ret);
        EXPECT_EQ(ret, 1);
        FakeluaDeleteState(s);
    }
}

TEST(test_xml, encode_text_node) {
    for (auto jit_type: AllJitTypes()) {
        State *s = FakeluaNewState();
        ASSERT_NE(s, nullptr);
        CompileConfig config;
        CompileFile(s, "./xml/test_xml_basic.lua", config);
        int64_t ret = 0;
        Call(s, jit_type, "XmlTest.test_encode_text_node", ret);
        EXPECT_EQ(ret, 1);
        FakeluaDeleteState(s);
    }
}

TEST(test_xml, encode_scalar_types) {
    for (auto jit_type: AllJitTypes()) {
        State *s = FakeluaNewState();
        ASSERT_NE(s, nullptr);
        CompileConfig config;
        CompileFile(s, "./xml/test_xml_basic.lua", config);
        int64_t ret = 0;
        Call(s, jit_type, "XmlTest.test_encode_scalar_types", ret);
        EXPECT_EQ(ret, 1);
        FakeluaDeleteState(s);
    }
}

TEST(test_xml, encode_array) {
    for (auto jit_type: AllJitTypes()) {
        State *s = FakeluaNewState();
        ASSERT_NE(s, nullptr);
        CompileConfig config;
        CompileFile(s, "./xml/test_xml_basic.lua", config);
        int64_t ret = 0;
        Call(s, jit_type, "XmlTest.test_encode_array", ret);
        EXPECT_EQ(ret, 1);
        FakeluaDeleteState(s);
    }
}

TEST(test_xml, encode_cyclic) {
    for (auto jit_type: AllJitTypes()) {
        State *s = FakeluaNewState();
        ASSERT_NE(s, nullptr);
        CompileConfig config;
        CompileFile(s, "./xml/test_xml_basic.lua", config);
        int64_t ret = 0;
        Call(s, jit_type, "XmlTest.test_encode_cyclic", ret);
        EXPECT_EQ(ret, 1);
        FakeluaDeleteState(s);
    }
}

TEST(test_xml, encode_nested) {
    for (auto jit_type: AllJitTypes()) {
        State *s = FakeluaNewState();
        ASSERT_NE(s, nullptr);
        CompileConfig config;
        CompileFile(s, "./xml/test_xml_basic.lua", config);
        int64_t ret = 0;
        Call(s, jit_type, "XmlTest.test_encode_nested", ret);
        EXPECT_EQ(ret, 1);
        FakeluaDeleteState(s);
    }
}

TEST(test_xml, encode_top_scalar) {
    for (auto jit_type: AllJitTypes()) {
        State *s = FakeluaNewState();
        ASSERT_NE(s, nullptr);
        CompileConfig config;
        CompileFile(s, "./xml/test_xml_basic.lua", config);
        int64_t ret = 0;
        Call(s, jit_type, "XmlTest.test_encode_top_scalar", ret);
        EXPECT_EQ(ret, 1);
        FakeluaDeleteState(s);
    }
}

TEST(test_xml, encode_empty_table) {
    for (auto jit_type: AllJitTypes()) {
        State *s = FakeluaNewState();
        ASSERT_NE(s, nullptr);
        CompileConfig config;
        CompileFile(s, "./xml/test_xml_basic.lua", config);
        int64_t ret = 0;
        Call(s, jit_type, "XmlTest.test_encode_empty_table", ret);
        EXPECT_EQ(ret, 1);
        FakeluaDeleteState(s);
    }
}

TEST(test_xml, decode_too_deep) {
    for (auto jit_type: AllJitTypes()) {
        State *s = FakeluaNewState();
        ASSERT_NE(s, nullptr);
        CompileConfig config;
        CompileFile(s, "./xml/test_xml_basic.lua", config);
        int64_t ret = 0;
        Call(s, jit_type, "XmlTest.test_decode_too_deep", ret);
        EXPECT_EQ(ret, 1);
        FakeluaDeleteState(s);
    }
}

TEST(test_xml, repeated_siblings_nested_arrays_and_scalar_roots) {
    FakeluaStateGuard state;
    CompileFile(state.GetState(), "./xml/test_xml_structure_contracts.lua", {});
    for (auto backend: AllJitTypes()) {
        int64_t result = 0;
        Call(state.GetState(), backend, "test_xml_structure_contracts", result);
        EXPECT_EQ(result, 1) << JitTypeName(backend);
    }
}

TEST(test_xml, decode_documents_without_elements_and_encode_sparse_or_keyed_lists) {
    FakeluaStateGuard state;
    CompileString(state.GetState(), ReadLuaSource("./xml/test_xml_no_element_and_sparse_lists.lua"),
                  {});
    int64_t result = 0;
    for (auto backend: {JIT_INTERP, JIT_TCC, JIT_GCC}) {
        result = 0;
        Call(state.GetState(), backend, "test_xml_document_shapes", result);
        EXPECT_EQ(result, 1) << JitTypeName(backend);
    }
    return;
}

TEST(test_xml, single_root_with_scalar_value_and_unsupported_child_values) {
    FakeluaStateGuard state;
    CompileString(state.GetState(), ReadLuaSource("./xml/test_xml_single_root_scalar_unsupported_children.lua"),
                  {});
    int64_t result = 0;
    CallAll(state.GetState(), "test_xml_scalar_root_values", result);
    EXPECT_EQ(result, 1);
}
