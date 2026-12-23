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
    CompileString(state.GetState(), R"LUA(
        package "main"
        function test_xml_document_shapes()
            local ok_comment, only_comment = pcall(function() return xml.decode("<!-- just a comment -->") end)
            if ok_comment and type(only_comment) ~= "table" then return -1 end
            local ok_decl, decl_only = pcall(function() return xml.decode("<?xml version=\"1.0\"?>") end)
            if ok_decl and type(decl_only) ~= "table" then return -2 end
            local sparse = xml.encode({root = {[1] = "a", [3] = "b"}})
            if type(sparse) ~= "string" then return -3 end
            local zero_key = xml.encode({root = {[0] = "z", name = "n"}})
            if type(zero_key) ~= "string" then return -4 end
            local big_key = xml.encode({root = {[2000000] = "big"}})
            if type(big_key) ~= "string" then return -5 end
            local bool_val = xml.encode({root = {flag = false, fn_text = "x"}})
            if string.find(bool_val, "false", 1, true) == nil then return -6 end
            local with_comment = xml.decode("<root><!-- c --><?pi data?><child>v</child></root>")
            if type(with_comment) ~= "table" then return -7 end
            return 1
        end
    )LUA",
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
    CompileString(state.GetState(), R"LUA(
        package "main"
        function test_xml_scalar_root_values()
            local s = xml.encode({root = "hello"})
            if string.find(s, "<root>hello</root>", 1, true) == nil then return -1 end
            s = xml.encode({root = 42})
            if string.find(s, "<root>42</root>", 1, true) == nil then return -2 end
            s = xml.encode({root = 2.5})
            if string.find(s, "2.5", 1, true) == nil then return -3 end
                        s = xml.encode({root = {child = function() end, other = "x"}})
            if type(s) ~= "string" then return -4 end
            s = xml.encode({root = {list = {1, 2}, names = {first = "a", second = "b"}}})
            if string.find(s, "names", 1, true) == nil then return -5 end
            s = xml.encode({alpha = "a", beta = "b"})
            if string.find(s, "<root>", 1, true) == nil then return -6 end
            s = xml.encode(function() end)
            if string.find(s, "<root", 1, true) == nil then return -7 end
            return 1
        end
    )LUA",
                  {});
    int64_t result = 0;
    CallAll(state.GetState(), "test_xml_scalar_root_values", result);
    EXPECT_EQ(result, 1);
}
