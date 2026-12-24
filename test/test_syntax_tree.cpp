#include "compile/compiler.h"
#include "compile/semantic_analysis.h"
#include "compile/syntax_tree.h"
#include "fakelua.h"
#include "test_jit.h"
#include "gtest/gtest.h"
#include <memory>
#include <string>
#include <vector>

using namespace fakelua;

TEST(syntax_tree, CompileString) {
    const FakeluaStateGuard guard;
    const auto s = guard.GetState();
    ASSERT_NE(s, nullptr);

    Compiler c(s);
    const auto chunk = c.CompileString(ReadLuaSource("./syntax/test_syntax_compile_string_assignment.lua"), {true}).chunk;
    ASSERT_NE(chunk, nullptr);

    auto dumpstr = chunk->Dump(0);
    LOG_INFO(s, "test", "{}", dumpstr);

    const auto wantstr = ""
                         "(block)[1:1]\n"
                         "  (assign)[1:3]\n"
                         "    (varlist)[1:1]\n"
                         "      (var)[1:1]\n"
                         "        type: simple\n"
                         "        name: a\n"
                         "    (explist)[1:5]\n"
                         "      (exp)[1:5]\n"
                         "        type: number\n"
                         "        value: 1\n";

    ASSERT_EQ(dumpstr, wantstr);
}

TEST(syntax_tree, label) {
    const FakeluaStateGuard guard;
    const auto s = guard.GetState();
    ASSERT_NE(s, nullptr);

    Compiler c(s);
    const auto chunk = c.CompileFile("./syntax/test_label.lua", {true}).chunk;
    ASSERT_NE(chunk, nullptr);

    auto dumpstr = chunk->Dump(0);
    LOG_INFO(s, "test", "{}", dumpstr);

    const auto wantstr = ""
                         "(block)[1:1]\n"
                         "  aa(label)[1:3]\n"
                         "  bb(label)[3:3]\n";

    ASSERT_EQ(dumpstr, wantstr);
}

TEST(syntax_tree, assign_simple) {
    const FakeluaStateGuard guard;
    const auto s = guard.GetState();
    ASSERT_NE(s, nullptr);

    Compiler c(s);
    const auto chunk = c.CompileFile("./syntax/test_assign_simple.lua", {true}).chunk;
    ASSERT_NE(chunk, nullptr);

    auto dumpstr = chunk->Dump(0);
    LOG_INFO(s, "test", "{}", dumpstr);

    const auto wantstr = ""
                         "(block)[5:1]\n"
                         "  (assign)[5:3]\n"
                         "    (varlist)[5:1]\n"
                         "      (var)[5:1]\n"
                         "        type: simple\n"
                         "        name: a\n"
                         "    (explist)[5:5]\n"
                         "      (exp)[5:5]\n"
                         "        type: number\n"
                         "        value: 1\n";

    ASSERT_EQ(dumpstr, wantstr);
}

TEST(syntax_tree, assign) {
    const FakeluaStateGuard guard;
    const auto s = guard.GetState();
    ASSERT_NE(s, nullptr);

    Compiler c(s);
    const auto chunk = c.CompileFile("./syntax/test_assign.lua", {true}).chunk;
    ASSERT_NE(chunk, nullptr);

    auto dumpstr = chunk->Dump(0);
    LOG_INFO(s, "test", "{}", dumpstr);

    const auto wantstr = ""
                         "(block)[2:1]\n"
                         "  (assign)[2:14]\n"
                         "    (varlist)[2:1]\n"
                         "      (var)[2:1]\n"
                         "        type: simple\n"
                         "        name: a\n"
                         "      (var)[2:5]\n"
                         "        type: square\n"
                         "        (prefixexp)[2:4]\n"
                         "          type: var\n"
                         "          (var)[2:4]\n"
                         "            type: simple\n"
                         "            name: b\n"
                         "        (exp)[2:6]\n"
                         "          type: number\n"
                         "          value: 2\n"
                         "      (var)[2:11]\n"
                         "        type: dot\n"
                         "        (prefixexp)[2:10]\n"
                         "          type: var\n"
                         "          (var)[2:10]\n"
                         "            type: simple\n"
                         "            name: c\n"
                         "        name: d\n"
                         "    (explist)[2:16]\n"
                         "      (exp)[2:16]\n"
                         "        type: nil\n"
                         "        value: \n"
                         "      (exp)[2:21]\n"
                         "        type: tableconstructor\n"
                         "        value: \n"
                         "        (tableconstructor)[2:21]\n"
                         "      (exp)[2:25]\n"
                         "        type: binop\n"
                         "        value: \n"
                         "        (exp)[2:25]\n"
                         "          type: prefixexp\n"
                         "          value: \n"
                         "          (prefixexp)[2:25]\n"
                         "            type: var\n"
                         "            (var)[2:25]\n"
                         "              type: simple\n"
                         "              name: e\n"
                         "        (binop)[2:27]\n"
                         "          op: PLUS\n"
                         "        (exp)[2:29]\n"
                         "          type: prefixexp\n"
                         "          value: \n"
                         "          (prefixexp)[2:29]\n"
                         "            type: var\n"
                         "            (var)[2:29]\n"
                         "              type: simple\n"
                         "              name: f\n";

    ASSERT_EQ(dumpstr, wantstr);
}

TEST(syntax_tree, function_call) {
    const FakeluaStateGuard guard;
    const auto s = guard.GetState();
    ASSERT_NE(s, nullptr);

    Compiler c(s);
    const auto chunk = c.CompileFile("./syntax/test_function_call.lua", {true}).chunk;
    ASSERT_NE(chunk, nullptr);

    auto dumpstr = chunk->Dump(0);
    LOG_INFO(s, "test", "{}", dumpstr);

    const auto wantstr = ""
                         "(block)[1:1]\n"
                         "  (functioncall)[1:1]\n"
                         "    (prefixexp)[1:1]\n"
                         "      type: functioncall\n"
                         "      (functioncall)[1:1]\n"
                         "        (prefixexp)[1:1]\n"
                         "          type: var\n"
                         "          (var)[1:7]\n"
                         "            type: dot\n"
                         "            (prefixexp)[1:1]\n"
                         "              type: var\n"
                         "              (var)[1:4]\n"
                         "                type: square\n"
                         "                (prefixexp)[1:1]\n"
                         "                  type: var\n"
                         "                  (var)[1:2]\n"
                         "                    type: dot\n"
                         "                    (prefixexp)[1:1]\n"
                         "                      type: var\n"
                         "                      (var)[1:1]\n"
                         "                        type: simple\n"
                         "                        name: a\n"
                         "                    name: b\n"
                         "                (exp)[1:5]\n"
                         "                  type: number\n"
                         "                  value: 1\n"
                         "            name: func_a\n"
                         "        (args)[1:14]\n"
                         "          (explist)[1:15]\n"
                         "            (exp)[1:15]\n"
                         "              type: prefixexp\n"
                         "              value: \n"
                         "              (prefixexp)[1:15]\n"
                         "                type: var\n"
                         "                (var)[1:15]\n"
                         "                  type: simple\n"
                         "                  name: a\n"
                         "            (exp)[1:18]\n"
                         "              type: prefixexp\n"
                         "              value: \n"
                         "              (prefixexp)[1:18]\n"
                         "                type: var\n"
                         "                (var)[1:18]\n"
                         "                  type: simple\n"
                         "                  name: b\n"
                         "            (exp)[1:21]\n"
                         "              type: prefixexp\n"
                         "              value: \n"
                         "              (prefixexp)[1:21]\n"
                         "                type: var\n"
                         "                (var)[1:21]\n"
                         "                  type: simple\n"
                         "                  name: c\n"
                         "    name: func_c\n"
                         "    (args)[1:30]\n"
                         "      empty\n";

    ASSERT_EQ(dumpstr, wantstr);
}

TEST(syntax_tree, break) {
    const FakeluaStateGuard guard;
    const auto s = guard.GetState();
    ASSERT_NE(s, nullptr);

    Compiler c(s);
    const auto chunk = c.CompileFile("./syntax/test_break.lua", {true}).chunk;
    ASSERT_NE(chunk, nullptr);

    auto dumpstr = chunk->Dump(0);
    LOG_INFO(s, "test", "{}", dumpstr);

    const auto wantstr = ""
                         "(block)[1:1]\n"
                         "  (while)[1:1]\n"
                         "    (exp)[1:7]\n"
                         "      type: true\n"
                         "      value: \n"
                         "    (block)[2:5]\n"
                         "      (break)[2:5]\n";

    ASSERT_EQ(dumpstr, wantstr);
}

TEST(syntax_tree, continue) {
    const FakeluaStateGuard guard;
    const auto s = guard.GetState();
    ASSERT_NE(s, nullptr);

    Compiler c(s);
    const auto chunk = c.CompileFile("./syntax/test_continue.lua", {true}).chunk;
    ASSERT_NE(chunk, nullptr);

    auto dumpstr = chunk->Dump(0);
    LOG_INFO(s, "test", "{}", dumpstr);

    const auto wantstr = ""
                         "(block)[1:1]\n"
                         "  (local_var)[1:1]\n"
                         "    (namelist)[1:7]\n"
                         "      name: a\n"
                         "    (explist)[1:11]\n"
                         "      (exp)[1:11]\n"
                         "        type: tableconstructor\n"
                         "        value: \n"
                         "        (tableconstructor)[1:11]\n"
                         "          (fieldlist)[1:13]\n"
                         "            (field)[1:13]\n"
                         "              type: object\n"
                         "              name: b\n"
                         "              (exp)[1:17]\n"
                         "                type: number\n"
                         "                value: 1\n"
                         "            (field)[1:20]\n"
                         "              type: object\n"
                         "              name: c\n"
                         "              (exp)[1:24]\n"
                         "                type: string\n"
                         "                value: 2\n"
                         "  (goto)[2:6]\n"
                         "    label: skip\n"
                         "  skip(label)[3:4]\n";

    ASSERT_EQ(dumpstr, wantstr);
}

TEST(syntax_tree, native_continue) {
    const FakeluaStateGuard guard;
    const auto s = guard.GetState();
    ASSERT_NE(s, nullptr);

    Compiler c(s);
    const auto chunk = c.CompileFile("./syntax/test_native_continue.lua", {true}).chunk;
    ASSERT_NE(chunk, nullptr);

    auto dumpstr = chunk->Dump(0);
    LOG_INFO(s, "test", "{}", dumpstr);

    const auto wantstr = ""
                         "(block)[1:1]\n"
                         "  (for_loop)[1:1]\n"
                         "    name: i\n"
                         "    (exp)[1:9]\n"
                         "      type: number\n"
                         "      value: 1\n"
                         "    (exp)[1:12]\n"
                         "      type: number\n"
                         "      value: 3\n"
                         "    (block)[2:5]\n"
                         "      (continue)[2:5]\n";

    ASSERT_EQ(dumpstr, wantstr);
}

TEST(syntax_tree, do_end) {
    const FakeluaStateGuard guard;
    const auto s = guard.GetState();
    ASSERT_NE(s, nullptr);

    Compiler c(s);
    const auto chunk = c.CompileFile("./syntax/test_do_end.lua", {true}).chunk;
    ASSERT_NE(chunk, nullptr);

    auto dumpstr = chunk->Dump(0);
    LOG_INFO(s, "test", "{}", dumpstr);

    const auto wantstr = ""
                         "(block)[1:1]\n"
                         "  (block)[1:4]\n"
                         "    (local_var)[1:4]\n"
                         "      (namelist)[1:10]\n"
                         "        name: a\n"
                         "      (explist)[1:14]\n"
                         "        (exp)[1:14]\n"
                         "          type: binop\n"
                         "          value: \n"
                         "          (exp)[1:14]\n"
                         "            type: prefixexp\n"
                         "            value: \n"
                         "            (prefixexp)[1:14]\n"
                         "              type: var\n"
                         "              (var)[1:15]\n"
                         "                type: dot\n"
                         "                (prefixexp)[1:14]\n"
                         "                  type: var\n"
                         "                  (var)[1:14]\n"
                         "                    type: simple\n"
                         "                    name: b\n"
                         "                name: c\n"
                         "          (binop)[1:18]\n"
                         "            op: OR\n"
                         "          (exp)[1:21]\n"
                         "            type: tableconstructor\n"
                         "            value: \n"
                         "            (tableconstructor)[1:21]\n";

    ASSERT_EQ(dumpstr, wantstr);
}

TEST(syntax_tree, while) {
    const FakeluaStateGuard guard;
    const auto s = guard.GetState();
    ASSERT_NE(s, nullptr);

    Compiler c(s);
    const auto chunk = c.CompileFile("./syntax/test_while.lua", {true}).chunk;
    ASSERT_NE(chunk, nullptr);

    auto dumpstr = chunk->Dump(0);
    LOG_INFO(s, "test", "{}", dumpstr);

    const auto wantstr = ""
                         "(block)[1:1]\n"
                         "  (while)[1:1]\n"
                         "    (exp)[1:7]\n"
                         "      type: unop\n"
                         "      value: \n"
                         "      (unop)[1:7]\n"
                         "        op: NOT\n"
                         "      (exp)[1:11]\n"
                         "        type: prefixexp\n"
                         "        value: \n"
                         "        (prefixexp)[1:11]\n"
                         "          type: functioncall\n"
                         "          (functioncall)[1:11]\n"
                         "            (prefixexp)[1:11]\n"
                         "              type: var\n"
                         "              (var)[1:11]\n"
                         "                type: simple\n"
                         "                name: loop\n"
                         "            (args)[1:15]\n"
                         "              empty\n"
                         "    (block)[1:18]\n";

    ASSERT_EQ(dumpstr, wantstr);
}

TEST(syntax_tree, repeat) {
    const FakeluaStateGuard guard;
    const auto s = guard.GetState();
    ASSERT_NE(s, nullptr);

    Compiler c(s);
    const auto chunk = c.CompileFile("./syntax/test_repeat.lua", {true}).chunk;
    ASSERT_NE(chunk, nullptr);

    auto dumpstr = chunk->Dump(0);
    LOG_INFO(s, "test", "{}", dumpstr);

    const auto wantstr = ""
                         "(block)[1:1]\n"
                         "  (repeat)[1:1]\n"
                         "    (block)[2:5]\n"
                         "      (assign)[2:7]\n"
                         "        (varlist)[2:5]\n"
                         "          (var)[2:5]\n"
                         "            type: simple\n"
                         "            name: n\n"
                         "        (explist)[2:9]\n"
                         "          (exp)[2:9]\n"
                         "            type: binop\n"
                         "            value: \n"
                         "            (exp)[2:9]\n"
                         "              type: prefixexp\n"
                         "              value: \n"
                         "              (prefixexp)[2:9]\n"
                         "                type: var\n"
                         "                (var)[2:9]\n"
                         "                  type: simple\n"
                         "                  name: n\n"
                         "            (binop)[2:11]\n"
                         "              op: PLUS\n"
                         "            (exp)[2:13]\n"
                         "              type: number\n"
                         "              value: 1\n"
                         "    (exp)[3:7]\n"
                         "      type: binop\n"
                         "      value: \n"
                         "      (exp)[3:7]\n"
                         "        type: prefixexp\n"
                         "        value: \n"
                         "        (prefixexp)[3:7]\n"
                         "          type: var\n"
                         "          (var)[3:7]\n"
                         "            type: simple\n"
                         "            name: n\n"
                         "      (binop)[3:9]\n"
                         "        op: EQUAL\n"
                         "      (exp)[3:12]\n"
                         "        type: number\n"
                         "        value: 0\n";

    ASSERT_EQ(dumpstr, wantstr);
}

TEST(syntax_tree, if) {
    const FakeluaStateGuard guard;
    const auto s = guard.GetState();
    ASSERT_NE(s, nullptr);

    Compiler c(s);
    const auto chunk = c.CompileFile("./syntax/test_if.lua", {true}).chunk;
    ASSERT_NE(chunk, nullptr);

    auto dumpstr = chunk->Dump(0);
    LOG_INFO(s, "test", "{}", dumpstr);

    const auto wantstr = ""
                         "(block)[1:1]\n"
                         "  (if)[1:1]\n"
                         "    (exp)[1:4]\n"
                         "      type: prefixexp\n"
                         "      value: \n"
                         "      (prefixexp)[1:4]\n"
                         "        type: exp\n"
                         "        (exp)[1:5]\n"
                         "          type: prefixexp\n"
                         "          value: \n"
                         "          (prefixexp)[1:5]\n"
                         "            type: var\n"
                         "            (var)[1:17]\n"
                         "              type: dot\n"
                         "              (prefixexp)[1:5]\n"
                         "                type: var\n"
                         "                (var)[1:9]\n"
                         "                  type: dot\n"
                         "                  (prefixexp)[1:5]\n"
                         "                    type: var\n"
                         "                    (var)[1:5]\n"
                         "                      type: simple\n"
                         "                      name: self\n"
                         "                  name: methods\n"
                         "              name: init\n"
                         "    (block)[2:5]\n"
                         "      (if)[2:5]\n"
                         "        (exp)[2:8]\n"
                         "          type: prefixexp\n"
                         "          value: \n"
                         "          (prefixexp)[2:8]\n"
                         "            type: exp\n"
                         "            (exp)[2:9]\n"
                         "              type: binop\n"
                         "              value: \n"
                         "              (exp)[2:9]\n"
                         "                type: prefixexp\n"
                         "                value: \n"
                         "                (prefixexp)[2:9]\n"
                         "                  type: functioncall\n"
                         "                  (functioncall)[2:9]\n"
                         "                    (prefixexp)[2:9]\n"
                         "                      type: var\n"
                         "                      (var)[2:9]\n"
                         "                        type: simple\n"
                         "                        name: tostring\n"
                         "                    (args)[2:17]\n"
                         "                      (explist)[2:18]\n"
                         "                        (exp)[2:18]\n"
                         "                          type: prefixexp\n"
                         "                          value: \n"
                         "                          (prefixexp)[2:18]\n"
                         "                            type: var\n"
                         "                            (var)[2:21]\n"
                         "                              type: square\n"
                         "                              (prefixexp)[2:18]\n"
                         "                                type: var\n"
                         "                                (var)[2:18]\n"
                         "                                  type: simple\n"
                         "                                  name: arg\n"
                         "                              (exp)[2:22]\n"
                         "                                type: number\n"
                         "                                value: 1\n"
                         "              (binop)[2:26]\n"
                         "                op: NOT_EQUAL\n"
                         "              (exp)[2:29]\n"
                         "                type: string\n"
                         "                value: ___CREATE_ONLY___\n"
                         "        (block)[3:9]\n"
                         "          (functioncall)[3:9]\n"
                         "            (prefixexp)[3:9]\n"
                         "              type: var\n"
                         "              (var)[3:9]\n"
                         "                type: simple\n"
                         "                name: obj\n"
                         "            name: init\n"
                         "            (args)[3:17]\n"
                         "              (explist)[3:18]\n"
                         "                (exp)[3:18]\n"
                         "                  type: prefixexp\n"
                         "                  value: \n"
                         "                  (prefixexp)[3:18]\n"
                         "                    type: functioncall\n"
                         "                    (functioncall)[3:18]\n"
                         "                      (prefixexp)[3:18]\n"
                         "                        type: var\n"
                         "                        (var)[3:18]\n"
                         "                          type: simple\n"
                         "                          name: unpack\n"
                         "                      (args)[3:24]\n"
                         "                        (explist)[3:25]\n"
                         "                          (exp)[3:25]\n"
                         "                            type: prefixexp\n"
                         "                            value: \n"
                         "                            (prefixexp)[3:25]\n"
                         "                              type: var\n"
                         "                              (var)[3:25]\n"
                         "                                type: simple\n"
                         "                                name: arg\n"
                         "        (elseif)[2:54]\n"
                         "        (block)[5:9]\n"
                         "          (assign)[5:31]\n"
                         "            (varlist)[5:9]\n"
                         "              (var)[5:12]\n"
                         "                type: dot\n"
                         "                (prefixexp)[5:9]\n"
                         "                  type: var\n"
                         "                  (var)[5:9]\n"
                         "                    type: simple\n"
                         "                    name: obj\n"
                         "                name: ___CREATE_ONLY___\n"
                         "            (explist)[5:33]\n"
                         "              (exp)[5:33]\n"
                         "                type: true\n"
                         "                value: \n"
                         "    (elseif)[7:1]\n"
                         "      (exp)[7:8]\n"
                         "        type: prefixexp\n"
                         "        value: \n"
                         "        (prefixexp)[7:8]\n"
                         "          type: exp\n"
                         "          (exp)[7:9]\n"
                         "            type: binop\n"
                         "            value: \n"
                         "            (exp)[7:9]\n"
                         "              type: prefixexp\n"
                         "              value: \n"
                         "              (prefixexp)[7:9]\n"
                         "                type: functioncall\n"
                         "                (functioncall)[7:9]\n"
                         "                  (prefixexp)[7:9]\n"
                         "                    type: var\n"
                         "                    (var)[7:9]\n"
                         "                      type: simple\n"
                         "                      name: tostring\n"
                         "                  (args)[7:17]\n"
                         "                    (explist)[7:18]\n"
                         "                      (exp)[7:18]\n"
                         "                        type: prefixexp\n"
                         "                        value: \n"
                         "                        (prefixexp)[7:18]\n"
                         "                          type: var\n"
                         "                          (var)[7:21]\n"
                         "                            type: square\n"
                         "                            (prefixexp)[7:18]\n"
                         "                              type: var\n"
                         "                              (var)[7:18]\n"
                         "                                type: simple\n"
                         "                                name: arg\n"
                         "                            (exp)[7:22]\n"
                         "                              type: number\n"
                         "                              value: 1\n"
                         "            (binop)[7:26]\n"
                         "              op: NOT_EQUAL\n"
                         "            (exp)[7:29]\n"
                         "              type: string\n"
                         "              value: ___CREATE_ONLY___\n"
                         "      (block)[8:5]\n"
                         "        (functioncall)[8:5]\n"
                         "          (prefixexp)[8:5]\n"
                         "            type: var\n"
                         "            (var)[8:5]\n"
                         "              type: simple\n"
                         "              name: error\n"
                         "          (args)[8:10]\n"
                         "            (explist)[8:11]\n"
                         "              (exp)[8:11]\n"
                         "                type: binop\n"
                         "                value: \n"
                         "                (exp)[8:11]\n"
                         "                  type: string\n"
                         "                  value: No init method found for class \n"
                         "                (binop)[8:45]\n"
                         "                  op: CONCAT\n"
                         "                (exp)[8:48]\n"
                         "                  type: prefixexp\n"
                         "                  value: \n"
                         "                  (prefixexp)[8:48]\n"
                         "                    type: var\n"
                         "                    (var)[8:52]\n"
                         "                      type: dot\n"
                         "                      (prefixexp)[8:48]\n"
                         "                        type: var\n"
                         "                        (var)[8:48]\n"
                         "                          type: simple\n"
                         "                          name: self\n"
                         "                      name: name\n";

    ASSERT_EQ(dumpstr, wantstr);
}

TEST(syntax_tree, string) {
    const FakeluaStateGuard guard;
    const auto s = guard.GetState();
    ASSERT_NE(s, nullptr);

    Compiler c(s);
    const auto chunk = c.CompileFile("./syntax/test_string.lua", {true}).chunk;
    ASSERT_NE(chunk, nullptr);

    auto dumpstr = chunk->Dump(0);
    LOG_INFO(s, "test", "{}", dumpstr);

    const auto wantstr = ""
                         "(block)[1:1]\n"
                         "  (assign)[1:3]\n"
                         "    (varlist)[1:1]\n"
                         "      (var)[1:1]\n"
                         "        type: simple\n"
                         "        name: a\n"
                         "    (explist)[1:5]\n"
                         "      (exp)[1:5]\n"
                         "        type: string\n"
                         "        value: a\n"
                         "  (assign)[2:3]\n"
                         "    (varlist)[2:1]\n"
                         "      (var)[2:1]\n"
                         "        type: simple\n"
                         "        name: b\n"
                         "    (explist)[2:5]\n"
                         "      (exp)[2:5]\n"
                         "        type: string\n"
                         "        value: b\n"
                         "  (assign)[3:3]\n"
                         "    (varlist)[3:1]\n"
                         "      (var)[3:1]\n"
                         "        type: simple\n"
                         "        name: c\n"
                         "    (explist)[3:5]\n"
                         "      (exp)[3:5]\n"
                         "        type: string\n"
                         "        value: 'c'\n"
                         "  (assign)[4:3]\n"
                         "    (varlist)[4:1]\n"
                         "      (var)[4:1]\n"
                         "        type: simple\n"
                         "        name: d\n"
                         "    (explist)[4:5]\n"
                         "      (exp)[4:5]\n"
                         "        type: string\n"
                         "        value: \"d\"\n"
                         "  (assign)[5:3]\n"
                         "    (varlist)[5:1]\n"
                         "      (var)[5:1]\n"
                         "        type: simple\n"
                         "        name: e\n"
                         "    (explist)[5:5]\n"
                         "      (exp)[5:5]\n"
                         "        type: string\n"
                         "        value: \"e\"\n"
                         "  (assign)[6:3]\n"
                         "    (varlist)[6:1]\n"
                         "      (var)[6:1]\n"
                         "        type: simple\n"
                         "        name: f\n"
                         "    (explist)[6:5]\n"
                         "      (exp)[6:5]\n"
                         "        type: string\n"
                         "        value: 'f'\n"
                         "  (assign)[7:3]\n"
                         "    (varlist)[7:1]\n"
                         "      (var)[7:1]\n"
                         "        type: simple\n"
                         "        name: g\n"
                         "    (explist)[7:5]\n"
                         "      (exp)[7:5]\n"
                         "        type: string\n"
                         "        value: g\n"
                         "g\n";

    ASSERT_EQ(dumpstr, wantstr);
}

TEST(syntax_tree, number) {
    const FakeluaStateGuard guard;
    const auto s = guard.GetState();
    ASSERT_NE(s, nullptr);

    Compiler c(s);
    const auto chunk = c.CompileFile("./syntax/test_number.lua", {true}).chunk;
    ASSERT_NE(chunk, nullptr);

    auto dumpstr = chunk->Dump(0);
    LOG_INFO(s, "test", "{}", dumpstr);

    const auto wantstr = ""
                         "(block)[1:1]\n"
                         "  (assign)[1:3]\n"
                         "    (varlist)[1:1]\n"
                         "      (var)[1:1]\n"
                         "        type: simple\n"
                         "        name: a\n"
                         "    (explist)[1:5]\n"
                         "      (exp)[1:5]\n"
                         "        type: number\n"
                         "        value: 1\n"
                         "  (assign)[2:3]\n"
                         "    (varlist)[2:1]\n"
                         "      (var)[2:1]\n"
                         "        type: simple\n"
                         "        name: b\n"
                         "    (explist)[2:5]\n"
                         "      (exp)[2:5]\n"
                         "        type: true\n"
                         "        value: \n"
                         "  (assign)[3:3]\n"
                         "    (varlist)[3:1]\n"
                         "      (var)[3:1]\n"
                         "        type: simple\n"
                         "        name: c\n"
                         "    (explist)[3:5]\n"
                         "      (exp)[3:5]\n"
                         "        type: false\n"
                         "        value: \n"
                         "  (assign)[4:3]\n"
                         "    (varlist)[4:1]\n"
                         "      (var)[4:1]\n"
                         "        type: simple\n"
                         "        name: d\n"
                         "    (explist)[4:5]\n"
                         "      (exp)[4:5]\n"
                         "        type: nil\n"
                         "        value: \n"
                         "  (assign)[5:3]\n"
                         "    (varlist)[5:1]\n"
                         "      (var)[5:1]\n"
                         "        type: simple\n"
                         "        name: e\n"
                         "    (explist)[5:5]\n"
                         "      (exp)[5:5]\n"
                         "        type: number\n"
                         "        value: 1.123\n"
                         "  (assign)[6:3]\n"
                         "    (varlist)[6:1]\n"
                         "      (var)[6:1]\n"
                         "        type: simple\n"
                         "        name: f\n"
                         "    (explist)[6:5]\n"
                         "      (exp)[6:5]\n"
                         "        type: unop\n"
                         "        value: \n"
                         "        (unop)[6:5]\n"
                         "          op: MINUS\n"
                         "        (exp)[6:6]\n"
                         "          type: number\n"
                         "          value: 2.234\n"
                         "  (assign)[7:3]\n"
                         "    (varlist)[7:1]\n"
                         "      (var)[7:1]\n"
                         "        type: simple\n"
                         "        name: g\n"
                         "    (explist)[7:5]\n"
                         "      (exp)[7:5]\n"
                         "        type: number\n"
                         "        value: 1.1e10\n"
                         "  (assign)[8:3]\n"
                         "    (varlist)[8:1]\n"
                         "      (var)[8:1]\n"
                         "        type: simple\n"
                         "        name: h\n"
                         "    (explist)[8:5]\n"
                         "      (exp)[8:5]\n"
                         "        type: unop\n"
                         "        value: \n"
                         "        (unop)[8:5]\n"
                         "          op: MINUS\n"
                         "        (exp)[8:6]\n"
                         "          type: number\n"
                         "          value: 1.1e-10\n"
                         "  (assign)[9:3]\n"
                         "    (varlist)[9:1]\n"
                         "      (var)[9:1]\n"
                         "        type: simple\n"
                         "        name: i\n"
                         "    (explist)[9:5]\n"
                         "      (exp)[9:5]\n"
                         "        type: number\n"
                         "        value: 0xff\n"
                         "  (assign)[10:3]\n"
                         "    (varlist)[10:1]\n"
                         "      (var)[10:1]\n"
                         "        type: simple\n"
                         "        name: j\n"
                         "    (explist)[10:5]\n"
                         "      (exp)[10:5]\n"
                         "        type: number\n"
                         "        value: 0x1e.ff\n"
                         "  (assign)[11:3]\n"
                         "    (varlist)[11:1]\n"
                         "      (var)[11:1]\n"
                         "        type: simple\n"
                         "        name: k\n"
                         "    (explist)[11:5]\n"
                         "      (exp)[11:5]\n"
                         "        type: unop\n"
                         "        value: \n"
                         "        (unop)[11:5]\n"
                         "          op: MINUS\n"
                         "        (exp)[11:6]\n"
                         "          type: number\n"
                         "          value: 0x3.1ap-4\n";

    ASSERT_EQ(dumpstr, wantstr);
}

TEST(syntax_tree, for_num) {
    const FakeluaStateGuard guard;
    const auto s = guard.GetState();
    ASSERT_NE(s, nullptr);

    Compiler c(s);
    const auto chunk = c.CompileFile("./syntax/test_for_num.lua", {true}).chunk;
    ASSERT_NE(chunk, nullptr);

    auto dumpstr = chunk->Dump(0);
    LOG_INFO(s, "test", "{}", dumpstr);

    const auto wantstr = ""
                         "(block)[1:1]\n"
                         "  (for_loop)[1:1]\n"
                         "    name: n\n"
                         "    (exp)[1:9]\n"
                         "      type: number\n"
                         "      value: 1\n"
                         "    (exp)[1:12]\n"
                         "      type: number\n"
                         "      value: 10\n"
                         "    (block)[2:5]\n"
                         "      (functioncall)[2:5]\n"
                         "        (prefixexp)[2:5]\n"
                         "          type: var\n"
                         "          (var)[2:5]\n"
                         "            type: simple\n"
                         "            name: print\n"
                         "        (args)[2:10]\n"
                         "          (explist)[2:11]\n"
                         "            (exp)[2:11]\n"
                         "              type: prefixexp\n"
                         "              value: \n"
                         "              (prefixexp)[2:11]\n"
                         "                type: var\n"
                         "                (var)[2:11]\n"
                         "                  type: simple\n"
                         "                  name: n\n"
                         "  (for_loop)[5:1]\n"
                         "    name: m\n"
                         "    (exp)[5:9]\n"
                         "      type: prefixexp\n"
                         "      value: \n"
                         "      (prefixexp)[5:9]\n"
                         "        type: functioncall\n"
                         "        (functioncall)[5:9]\n"
                         "          (prefixexp)[5:9]\n"
                         "            type: var\n"
                         "            (var)[5:9]\n"
                         "              type: simple\n"
                         "              name: ini\n"
                         "          (args)[5:12]\n"
                         "            empty\n"
                         "    (exp)[5:16]\n"
                         "      type: prefixexp\n"
                         "      value: \n"
                         "      (prefixexp)[5:16]\n"
                         "        type: var\n"
                         "        (var)[5:16]\n"
                         "          type: simple\n"
                         "          name: max\n"
                         "    (exp)[5:21]\n"
                         "      type: number\n"
                         "      value: 2\n"
                         "    (block)[6:5]\n"
                         "      (functioncall)[6:5]\n"
                         "        (prefixexp)[6:5]\n"
                         "          type: var\n"
                         "          (var)[6:5]\n"
                         "            type: simple\n"
                         "            name: print\n"
                         "        (args)[6:10]\n"
                         "          (explist)[6:11]\n"
                         "            (exp)[6:11]\n"
                         "              type: prefixexp\n"
                         "              value: \n"
                         "              (prefixexp)[6:11]\n"
                         "                type: var\n"
                         "                (var)[6:11]\n"
                         "                  type: simple\n"
                         "                  name: n\n";

    ASSERT_EQ(dumpstr, wantstr);
}

TEST(syntax_tree, for_in) {
    const FakeluaStateGuard guard;
    const auto s = guard.GetState();
    ASSERT_NE(s, nullptr);

    Compiler c(s);
    const auto chunk = c.CompileFile("./syntax/test_for_in.lua", {true}).chunk;
    ASSERT_NE(chunk, nullptr);

    auto dumpstr = chunk->Dump(0);
    LOG_INFO(s, "test", "{}", dumpstr);

    const auto wantstr = ""
                         "(block)[1:1]\n"
                         "  (for_in)[1:1]\n"
                         "    (namelist)[1:5]\n"
                         "      name: key\n"
                         "      name: value\n"
                         "    (explist)[1:19]\n"
                         "      (exp)[1:19]\n"
                         "        type: prefixexp\n"
                         "        value: \n"
                         "        (prefixexp)[1:19]\n"
                         "          type: functioncall\n"
                         "          (functioncall)[1:19]\n"
                         "            (prefixexp)[1:19]\n"
                         "              type: var\n"
                         "              (var)[1:19]\n"
                         "                type: simple\n"
                         "                name: pairs\n"
                         "            (args)[1:24]\n"
                         "              (explist)[1:25]\n"
                         "                (exp)[1:25]\n"
                         "                  type: prefixexp\n"
                         "                  value: \n"
                         "                  (prefixexp)[1:25]\n"
                         "                    type: var\n"
                         "                    (var)[1:25]\n"
                         "                      type: simple\n"
                         "                      name: data\n"
                         "    (block)[2:5]\n"
                         "      (functioncall)[2:5]\n"
                         "        (prefixexp)[2:5]\n"
                         "          type: var\n"
                         "          (var)[2:5]\n"
                         "            type: simple\n"
                         "            name: print\n"
                         "        (args)[2:10]\n"
                         "          (explist)[2:11]\n"
                         "            (exp)[2:11]\n"
                         "              type: prefixexp\n"
                         "              value: \n"
                         "              (prefixexp)[2:11]\n"
                         "                type: var\n"
                         "                (var)[2:11]\n"
                         "                  type: simple\n"
                         "                  name: key\n"
                         "            (exp)[2:16]\n"
                         "              type: prefixexp\n"
                         "              value: \n"
                         "              (prefixexp)[2:16]\n"
                         "                type: var\n"
                         "                (var)[2:16]\n"
                         "                  type: simple\n"
                         "                  name: value\n"
                         "  (for_in)[5:1]\n"
                         "    (namelist)[5:5]\n"
                         "      name: key\n"
                         "    (explist)[5:12]\n"
                         "      (exp)[5:12]\n"
                         "        type: prefixexp\n"
                         "        value: \n"
                         "        (prefixexp)[5:12]\n"
                         "          type: functioncall\n"
                         "          (functioncall)[5:12]\n"
                         "            (prefixexp)[5:12]\n"
                         "              type: var\n"
                         "              (var)[5:12]\n"
                         "                type: simple\n"
                         "                name: pairs\n"
                         "            (args)[5:17]\n"
                         "              (explist)[5:18]\n"
                         "                (exp)[5:18]\n"
                         "                  type: prefixexp\n"
                         "                  value: \n"
                         "                  (prefixexp)[5:18]\n"
                         "                    type: var\n"
                         "                    (var)[5:18]\n"
                         "                      type: simple\n"
                         "                      name: data\n"
                         "    (block)[6:5]\n"
                         "      (assign)[6:15]\n"
                         "        (varlist)[6:5]\n"
                         "          (var)[6:9]\n"
                         "            type: square\n"
                         "            (prefixexp)[6:5]\n"
                         "              type: var\n"
                         "              (var)[6:5]\n"
                         "                type: simple\n"
                         "                name: data\n"
                         "            (exp)[6:10]\n"
                         "              type: prefixexp\n"
                         "              value: \n"
                         "              (prefixexp)[6:10]\n"
                         "                type: var\n"
                         "                (var)[6:10]\n"
                         "                  type: simple\n"
                         "                  name: key\n"
                         "        (explist)[6:17]\n"
                         "          (exp)[6:17]\n"
                         "            type: nil\n"
                         "            value: \n";

    ASSERT_EQ(dumpstr, wantstr);
}

TEST(syntax_tree, function) {
    const FakeluaStateGuard guard;
    const auto s = guard.GetState();
    ASSERT_NE(s, nullptr);

    Compiler c(s);
    const auto chunk = c.CompileFile("./syntax/test_function.lua", {true}).chunk;
    ASSERT_NE(chunk, nullptr);

    auto dumpstr = chunk->Dump(0);
    LOG_INFO(s, "test", "{}", dumpstr);

    const auto wantstr = ""
                         "(block)[1:1]\n"
                         "  (function)[1:1]\n"
                         "    (funcname)[1:10]\n"
                         "      (funcnamelist)[1:10]\n"
                         "        name: func_a\n"
                         "      ColonName: \n"
                         "    (funcbody)[1:16]\n"
                         "      (block)[1:17]\n"
                         "  (function)[4:1]\n"
                         "    (funcname)[4:10]\n"
                         "      (funcnamelist)[4:10]\n"
                         "        name: _G\n"
                         "        name: a\n"
                         "        name: b\n"
                         "      ColonName: func_b\n"
                         "    (funcbody)[4:23]\n"
                         "      (parlist)[4:24]\n"
                         "        (namelist)[4:24]\n"
                         "          name: a\n"
                         "          name: b\n"
                         "          name: c\n"
                         "        VarParams: 1\n"
                         "      (block)[5:5]\n"
                         "        (return)[5:5]\n"
                         "          (explist)[5:12]\n"
                         "            (exp)[5:12]\n"
                         "              type: binop\n"
                         "              value: \n"
                         "              (exp)[5:12]\n"
                         "                type: binop\n"
                         "                value: \n"
                         "                (exp)[5:12]\n"
                         "                  type: prefixexp\n"
                         "                  value: \n"
                         "                  (prefixexp)[5:12]\n"
                         "                    type: var\n"
                         "                    (var)[5:12]\n"
                         "                      type: simple\n"
                         "                      name: a\n"
                         "                (binop)[5:14]\n"
                         "                  op: PLUS\n"
                         "                (exp)[5:16]\n"
                         "                  type: prefixexp\n"
                         "                  value: \n"
                         "                  (prefixexp)[5:16]\n"
                         "                    type: var\n"
                         "                    (var)[5:16]\n"
                         "                      type: simple\n"
                         "                      name: b\n"
                         "              (binop)[5:18]\n"
                         "                op: PLUS\n"
                         "              (exp)[5:20]\n"
                         "                type: prefixexp\n"
                         "                value: \n"
                         "                (prefixexp)[5:20]\n"
                         "                  type: var\n"
                         "                  (var)[5:20]\n"
                         "                    type: simple\n"
                         "                    name: c\n"
                         "  (local_function)[8:1]\n"
                         "    name: func_c\n"
                         "    (funcbody)[8:22]\n"
                         "      (parlist)[8:23]\n"
                         "        VarParams: 1\n"
                         "      (block)[9:5]\n"
                         "        (local_var)[9:5]\n"
                         "          (namelist)[9:11]\n"
                         "            name: param_list\n"
                         "          (explist)[9:24]\n"
                         "            (exp)[9:24]\n"
                         "              type: tableconstructor\n"
                         "              value: \n"
                         "              (tableconstructor)[9:24]\n"
                         "                (fieldlist)[9:26]\n"
                         "                  (field)[9:26]\n"
                         "                    type: array\n"
                         "                    (exp)[9:26]\n"
                         "                      type: VarParams\n"
                         "                      value: \n"
                         "        (for_loop)[10:5]\n"
                         "          name: i\n"
                         "          (exp)[10:13]\n"
                         "            type: number\n"
                         "            value: 1\n"
                         "          (exp)[10:16]\n"
                         "            type: unop\n"
                         "            value: \n"
                         "            (unop)[10:16]\n"
                         "              op: NUMBER_SIGN\n"
                         "            (exp)[10:17]\n"
                         "              type: prefixexp\n"
                         "              value: \n"
                         "              (prefixexp)[10:17]\n"
                         "                type: var\n"
                         "                (var)[10:17]\n"
                         "                  type: simple\n"
                         "                  name: param_list\n"
                         "          (block)[11:9]\n"
                         "            (functioncall)[11:9]\n"
                         "              (prefixexp)[11:9]\n"
                         "                type: var\n"
                         "                (var)[11:9]\n"
                         "                  type: simple\n"
                         "                  name: print\n"
                         "              (args)[11:14]\n"
                         "                (explist)[11:15]\n"
                         "                  (exp)[11:15]\n"
                         "                    type: prefixexp\n"
                         "                    value: \n"
                         "                    (prefixexp)[11:15]\n"
                         "                      type: var\n"
                         "                      (var)[11:25]\n"
                         "                        type: square\n"
                         "                        (prefixexp)[11:15]\n"
                         "                          type: var\n"
                         "                          (var)[11:15]\n"
                         "                            type: simple\n"
                         "                            name: param_list\n"
                         "                        (exp)[11:26]\n"
                         "                          type: prefixexp\n"
                         "                          value: \n"
                         "                          (prefixexp)[11:26]\n"
                         "                            type: var\n"
                         "                            (var)[11:26]\n"
                         "                              type: simple\n"
                         "                              name: i\n";

    ASSERT_EQ(dumpstr, wantstr);
}

TEST(syntax_tree, var) {
    const FakeluaStateGuard guard;
    const auto s = guard.GetState();
    ASSERT_NE(s, nullptr);

    Compiler c(s);
    const auto chunk = c.CompileFile("./syntax/test_var.lua", {true}).chunk;
    ASSERT_NE(chunk, nullptr);

    auto dumpstr = chunk->Dump(0);
    LOG_INFO(s, "test", "{}", dumpstr);

    const auto wantstr = ""
                         "(block)[1:1]\n"
                         "  (local_var)[1:1]\n"
                         "    (namelist)[1:7]\n"
                         "      name: any\n"
                         "  (local_var)[2:1]\n"
                         "    (namelist)[2:7]\n"
                         "      name: a\n"
                         "      name: b\n"
                         "      name: c\n"
                         "    (explist)[2:17]\n"
                         "      (exp)[2:17]\n"
                         "        type: number\n"
                         "        value: 1\n"
                         "      (exp)[2:20]\n"
                         "        type: string\n"
                         "        value: 2\n"
                         "      (exp)[2:25]\n"
                         "        type: prefixexp\n"
                         "        value: \n"
                         "        (prefixexp)[2:25]\n"
                         "          type: functioncall\n"
                         "          (functioncall)[2:25]\n"
                         "            (prefixexp)[2:25]\n"
                         "              type: var\n"
                         "              (var)[2:25]\n"
                         "                type: simple\n"
                         "                name: func\n"
                         "            (args)[2:29]\n"
                         "              empty\n";

    ASSERT_EQ(dumpstr, wantstr);
}

TEST(syntax_tree, var_attr) {
    const FakeluaStateGuard guard;
    const auto s = guard.GetState();
    ASSERT_NE(s, nullptr);

    Compiler c(s);
    const auto chunk = c.CompileFile("./syntax/test_var_attr.lua", {true}).chunk;
    ASSERT_NE(chunk, nullptr);

    auto dumpstr = chunk->Dump(0);
    LOG_INFO(s, "test", "{}", dumpstr);

    const auto wantstr = ""
                         "(block)[1:1]\n"
                         "  (local_var)[1:1]\n"
                         "    (namelist)[1:7]\n"
                         "      name: any\n"
                         "      attrib: const\n"
                         "  (local_var)[2:1]\n"
                         "    (namelist)[2:7]\n"
                         "      name: a\n"
                         "      name: b\n"
                         "      attrib: const\n"
                         "      name: c\n"
                         "    (explist)[2:25]\n"
                         "      (exp)[2:25]\n"
                         "        type: number\n"
                         "        value: 1\n"
                         "      (exp)[2:28]\n"
                         "        type: string\n"
                         "        value: 2\n"
                         "      (exp)[2:33]\n"
                         "        type: prefixexp\n"
                         "        value: \n"
                         "        (prefixexp)[2:33]\n"
                         "          type: functioncall\n"
                         "          (functioncall)[2:33]\n"
                         "            (prefixexp)[2:33]\n"
                         "              type: var\n"
                         "              (var)[2:33]\n"
                         "                type: simple\n"
                         "                name: func\n"
                         "            (args)[2:37]\n"
                         "              empty\n";

    ASSERT_EQ(dumpstr, wantstr);
}

TEST(syntax_tree, function_call_args) {
    const FakeluaStateGuard guard;
    const auto s = guard.GetState();
    ASSERT_NE(s, nullptr);

    Compiler c(s);
    const auto chunk = c.CompileFile("./syntax/test_function_call_args.lua", {true}).chunk;
    ASSERT_NE(chunk, nullptr);

    auto dumpstr = chunk->Dump(0);
    LOG_INFO(s, "test", "{}", dumpstr);

    const auto wantstr = ""
                         "(block)[1:1]\n"
                         "  (functioncall)[1:1]\n"
                         "    (prefixexp)[1:1]\n"
                         "      type: var\n"
                         "      (var)[1:1]\n"
                         "        type: simple\n"
                         "        name: a\n"
                         "    (args)[1:3]\n"
                         "      (tableconstructor)[1:3]\n"
                         "        (fieldlist)[1:5]\n"
                         "          (field)[1:5]\n"
                         "            type: object\n"
                         "            name: b\n"
                         "            (exp)[1:9]\n"
                         "              type: number\n"
                         "              value: 1\n"
                         "  (functioncall)[2:1]\n"
                         "    (prefixexp)[2:1]\n"
                         "      type: var\n"
                         "      (var)[2:1]\n"
                         "        type: simple\n"
                         "        name: c\n"
                         "    (args)[2:3]\n"
                         "      (exp)[2:3]\n"
                         "        type: string\n"
                         "        value: d\n";

    ASSERT_EQ(dumpstr, wantstr);
}

TEST(syntax_tree, constructor) {
    const FakeluaStateGuard guard;
    const auto s = guard.GetState();
    ASSERT_NE(s, nullptr);

    Compiler c(s);
    const auto chunk = c.CompileFile("./syntax/test_constructor.lua", {true}).chunk;
    ASSERT_NE(chunk, nullptr);

    auto dumpstr = chunk->Dump(0);
    LOG_INFO(s, "test", "{}", dumpstr);

    const auto wantstr = ""
                         "(block)[1:1]\n"
                         "  (assign)[1:3]\n"
                         "    (varlist)[1:1]\n"
                         "      (var)[1:1]\n"
                         "        type: simple\n"
                         "        name: a\n"
                         "    (explist)[1:5]\n"
                         "      (exp)[1:5]\n"
                         "        type: tableconstructor\n"
                         "        value: \n"
                         "        (tableconstructor)[1:5]\n"
                         "          (fieldlist)[2:5]\n"
                         "            (field)[2:5]\n"
                         "              type: array\n"
                         "              (exp)[2:6]\n"
                         "                type: number\n"
                         "                value: 2\n"
                         "              (exp)[2:11]\n"
                         "                type: number\n"
                         "                value: 1\n"
                         "            (field)[3:5]\n"
                         "              type: object\n"
                         "              name: a\n"
                         "              (exp)[3:9]\n"
                         "                type: number\n"
                         "                value: 2\n";

    ASSERT_EQ(dumpstr, wantstr);
}

TEST(syntax_tree, constructor_trailing_separator) {
    const FakeluaStateGuard guard;
    const auto s = guard.GetState();
    ASSERT_NE(s, nullptr);

    Compiler c(s);
    const auto chunk = c.CompileFile("./syntax/test_constructor_trailing_sep.lua", {true}).chunk;
    ASSERT_NE(chunk, nullptr);

    auto dumpstr = chunk->Dump(0);
    LOG_INFO(s, "test", "{}", dumpstr);

    // A trailing separator contributes no extra field, exactly like Lua 5.4.
    const auto wantstr = ""
                         "(block)[1:1]\n"
                         "  (assign)[1:3]\n"
                         "    (varlist)[1:1]\n"
                         "      (var)[1:1]\n"
                         "        type: simple\n"
                         "        name: a\n"
                         "    (explist)[1:5]\n"
                         "      (exp)[1:5]\n"
                         "        type: tableconstructor\n"
                         "        value: \n"
                         "        (tableconstructor)[1:5]\n"
                         "          (fieldlist)[1:6]\n"
                         "            (field)[1:6]\n"
                         "              type: array\n"
                         "              (exp)[1:6]\n"
                         "                type: number\n"
                         "                value: 1\n"
                         "            (field)[1:9]\n"
                         "              type: array\n"
                         "              (exp)[1:9]\n"
                         "                type: number\n"
                         "                value: 2\n"
                         "            (field)[1:12]\n"
                         "              type: array\n"
                         "              (exp)[1:12]\n"
                         "                type: number\n"
                         "                value: 3\n"
                         "  (assign)[2:3]\n"
                         "    (varlist)[2:1]\n"
                         "      (var)[2:1]\n"
                         "        type: simple\n"
                         "        name: b\n"
                         "    (explist)[2:5]\n"
                         "      (exp)[2:5]\n"
                         "        type: tableconstructor\n"
                         "        value: \n"
                         "        (tableconstructor)[2:5]\n"
                         "          (fieldlist)[2:6]\n"
                         "            (field)[2:6]\n"
                         "              type: array\n"
                         "              (exp)[2:6]\n"
                         "                type: number\n"
                         "                value: 1\n"
                         "            (field)[2:9]\n"
                         "              type: array\n"
                         "              (exp)[2:9]\n"
                         "                type: number\n"
                         "                value: 2\n"
                         "            (field)[2:12]\n"
                         "              type: array\n"
                         "              (exp)[2:12]\n"
                         "                type: number\n"
                         "                value: 3\n"
                         "  (assign)[3:3]\n"
                         "    (varlist)[3:1]\n"
                         "      (var)[3:1]\n"
                         "        type: simple\n"
                         "        name: c\n"
                         "    (explist)[3:5]\n"
                         "      (exp)[3:5]\n"
                         "        type: tableconstructor\n"
                         "        value: \n"
                         "        (tableconstructor)[3:5]\n"
                         "          (fieldlist)[3:6]\n"
                         "            (field)[3:6]\n"
                         "              type: object\n"
                         "              name: x\n"
                         "              (exp)[3:10]\n"
                         "                type: number\n"
                         "                value: 1\n"
                         "            (field)[3:13]\n"
                         "              type: object\n"
                         "              name: y\n"
                         "              (exp)[3:17]\n"
                         "                type: number\n"
                         "                value: 2\n"
                         "  (assign)[4:3]\n"
                         "    (varlist)[4:1]\n"
                         "      (var)[4:1]\n"
                         "        type: simple\n"
                         "        name: d\n"
                         "    (explist)[4:5]\n"
                         "      (exp)[4:5]\n"
                         "        type: tableconstructor\n"
                         "        value: \n"
                         "        (tableconstructor)[4:5]\n"
                         "          (fieldlist)[4:6]\n"
                         "            (field)[4:6]\n"
                         "              type: array\n"
                         "              (exp)[4:7]\n"
                         "                type: number\n"
                         "                value: 1\n"
                         "              (exp)[4:12]\n"
                         "                type: number\n"
                         "                value: 1\n";

    ASSERT_EQ(dumpstr, wantstr);
}

TEST(syntax_tree, function_exp) {
    const FakeluaStateGuard guard;
    const auto s = guard.GetState();
    ASSERT_NE(s, nullptr);

    Compiler c(s);
    const auto chunk = c.CompileFile("./syntax/test_function_exp.lua", {true}).chunk;
    ASSERT_NE(chunk, nullptr);

    auto dumpstr = chunk->Dump(0);
    LOG_INFO(s, "test", "{}", dumpstr);

    const auto wantstr = ""
                         "(block)[1:1]\n"
                         "  (assign)[1:3]\n"
                         "    (varlist)[1:1]\n"
                         "      (var)[1:1]\n"
                         "        type: simple\n"
                         "        name: a\n"
                         "    (explist)[1:5]\n"
                         "      (exp)[1:5]\n"
                         "        type: functiondef\n"
                         "        value: \n"
                         "        (functiondef)[1:5]\n"
                         "          (funcbody)[1:13]\n"
                         "            (parlist)[1:14]\n"
                         "              (namelist)[1:14]\n"
                         "                name: b\n"
                         "            (block)[1:15]\n";

    ASSERT_EQ(dumpstr, wantstr);
}

TEST(syntax_tree, binop) {
    const FakeluaStateGuard guard;
    const auto s = guard.GetState();
    ASSERT_NE(s, nullptr);

    Compiler c(s);
    const auto chunk = c.CompileFile("./syntax/test_binop.lua", {true}).chunk;
    ASSERT_NE(chunk, nullptr);

    auto dumpstr = chunk->Dump(0);
    LOG_INFO(s, "test", "{}", dumpstr);

    const auto wantstr = ""
                         "(block)[1:1]\n"
                         "  (assign)[1:3]\n"
                         "    (varlist)[1:1]\n"
                         "      (var)[1:1]\n"
                         "        type: simple\n"
                         "        name: a\n"
                         "    (explist)[1:5]\n"
                         "      (exp)[1:5]\n"
                         "        type: binop\n"
                         "        value: \n"
                         "        (exp)[1:5]\n"
                         "          type: prefixexp\n"
                         "          value: \n"
                         "          (prefixexp)[1:5]\n"
                         "            type: exp\n"
                         "            (exp)[1:6]\n"
                         "              type: binop\n"
                         "              value: \n"
                         "              (exp)[1:6]\n"
                         "                type: prefixexp\n"
                         "                value: \n"
                         "                (prefixexp)[1:6]\n"
                         "                  type: var\n"
                         "                  (var)[1:6]\n"
                         "                    type: simple\n"
                         "                    name: b\n"
                         "              (binop)[1:8]\n"
                         "                op: POW\n"
                         "              (exp)[1:10]\n"
                         "                type: prefixexp\n"
                         "                value: \n"
                         "                (prefixexp)[1:10]\n"
                         "                  type: var\n"
                         "                  (var)[1:10]\n"
                         "                    type: simple\n"
                         "                    name: c\n"
                         "        (binop)[1:13]\n"
                         "          op: XOR\n"
                         "        (exp)[1:15]\n"
                         "          type: prefixexp\n"
                         "          value: \n"
                         "          (prefixexp)[1:15]\n"
                         "            type: var\n"
                         "            (var)[1:15]\n"
                         "              type: simple\n"
                         "              name: d\n";

    ASSERT_EQ(dumpstr, wantstr);
}

TEST(syntax_tree, test_binop_order1) {
    const FakeluaStateGuard guard;
    const auto s = guard.GetState();
    ASSERT_NE(s, nullptr);

    Compiler c(s);
    const auto chunk = c.CompileFile("./syntax/test_binop_order1.lua", {true}).chunk;
    ASSERT_NE(chunk, nullptr);

    auto dumpstr = chunk->Dump(0);
    LOG_INFO(s, "test", "{}", dumpstr);

    const auto wantstr = ""
                         "(block)[1:1]\n"
                         "  (assign)[1:3]\n"
                         "    (varlist)[1:1]\n"
                         "      (var)[1:1]\n"
                         "        type: simple\n"
                         "        name: a\n"
                         "    (explist)[1:5]\n"
                         "      (exp)[1:5]\n"
                         "        type: binop\n"
                         "        value: \n"
                         "        (exp)[1:5]\n"
                         "          type: binop\n"
                         "          value: \n"
                         "          (exp)[1:5]\n"
                         "            type: prefixexp\n"
                         "            value: \n"
                         "            (prefixexp)[1:5]\n"
                         "              type: var\n"
                         "              (var)[1:5]\n"
                         "                type: simple\n"
                         "                name: b\n"
                         "          (binop)[1:7]\n"
                         "            op: SLASH\n"
                         "          (exp)[1:9]\n"
                         "            type: number\n"
                         "            value: 2\n"
                         "        (binop)[1:11]\n"
                         "          op: PLUS\n"
                         "        (exp)[1:13]\n"
                         "          type: number\n"
                         "          value: 1\n";

    ASSERT_EQ(dumpstr, wantstr);
}

TEST(syntax_tree, test_binop_order2) {
    const FakeluaStateGuard guard;
    const auto s = guard.GetState();
    ASSERT_NE(s, nullptr);

    Compiler c(s);
    const auto chunk = c.CompileFile("./syntax/test_binop_order2.lua", {true}).chunk;
    ASSERT_NE(chunk, nullptr);

    auto dumpstr = chunk->Dump(0);
    LOG_INFO(s, "test", "{}", dumpstr);

    const auto wantstr = ""
                         "(block)[1:1]\n"
                         "  (assign)[1:3]\n"
                         "    (varlist)[1:1]\n"
                         "      (var)[1:1]\n"
                         "        type: simple\n"
                         "        name: a\n"
                         "    (explist)[1:5]\n"
                         "      (exp)[1:5]\n"
                         "        type: binop\n"
                         "        value: \n"
                         "        (exp)[1:5]\n"
                         "          type: binop\n"
                         "          value: \n"
                         "          (exp)[1:5]\n"
                         "            type: prefixexp\n"
                         "            value: \n"
                         "            (prefixexp)[1:5]\n"
                         "              type: var\n"
                         "              (var)[1:5]\n"
                         "                type: simple\n"
                         "                name: a\n"
                         "          (binop)[1:7]\n"
                         "            op: PLUS\n"
                         "          (exp)[1:9]\n"
                         "            type: prefixexp\n"
                         "            value: \n"
                         "            (prefixexp)[1:9]\n"
                         "              type: var\n"
                         "              (var)[1:9]\n"
                         "                type: simple\n"
                         "                name: i\n"
                         "        (binop)[1:11]\n"
                         "          op: LESS\n"
                         "        (exp)[1:13]\n"
                         "          type: binop\n"
                         "          value: \n"
                         "          (exp)[1:13]\n"
                         "            type: binop\n"
                         "            value: \n"
                         "            (exp)[1:13]\n"
                         "              type: prefixexp\n"
                         "              value: \n"
                         "              (prefixexp)[1:13]\n"
                         "                type: var\n"
                         "                (var)[1:13]\n"
                         "                  type: simple\n"
                         "                  name: b\n"
                         "            (binop)[1:15]\n"
                         "              op: SLASH\n"
                         "            (exp)[1:17]\n"
                         "              type: number\n"
                         "              value: 2\n"
                         "          (binop)[1:19]\n"
                         "            op: PLUS\n"
                         "          (exp)[1:21]\n"
                         "            type: number\n"
                         "            value: 1\n";

    ASSERT_EQ(dumpstr, wantstr);
}

TEST(syntax_tree, test_binop_order3) {
    const FakeluaStateGuard guard;
    const auto s = guard.GetState();
    ASSERT_NE(s, nullptr);

    Compiler c(s);
    const auto chunk = c.CompileFile("./syntax/test_binop_order3.lua", {true}).chunk;
    ASSERT_NE(chunk, nullptr);

    auto dumpstr = chunk->Dump(0);
    LOG_INFO(s, "test", "{}", dumpstr);

    const auto wantstr = ""
                         "(block)[1:1]\n"
                         "  (assign)[1:3]\n"
                         "    (varlist)[1:1]\n"
                         "      (var)[1:1]\n"
                         "        type: simple\n"
                         "        name: a\n"
                         "    (explist)[1:5]\n"
                         "      (exp)[1:5]\n"
                         "        type: binop\n"
                         "        value: \n"
                         "        (exp)[1:5]\n"
                         "          type: number\n"
                         "          value: 5\n"
                         "        (binop)[1:7]\n"
                         "          op: PLUS\n"
                         "        (exp)[1:9]\n"
                         "          type: binop\n"
                         "          value: \n"
                         "          (exp)[1:9]\n"
                         "            type: binop\n"
                         "            value: \n"
                         "            (exp)[1:9]\n"
                         "              type: prefixexp\n"
                         "              value: \n"
                         "              (prefixexp)[1:9]\n"
                         "                type: var\n"
                         "                (var)[1:9]\n"
                         "                  type: simple\n"
                         "                  name: x\n"
                         "            (binop)[1:11]\n"
                         "              op: POW\n"
                         "            (exp)[1:13]\n"
                         "              type: number\n"
                         "              value: 2\n"
                         "          (binop)[1:15]\n"
                         "            op: STAR\n"
                         "          (exp)[1:17]\n"
                         "            type: number\n"
                         "            value: 8\n";

    ASSERT_EQ(dumpstr, wantstr);
}

TEST(syntax_tree, test_binop_order4) {
    const FakeluaStateGuard guard;
    const auto s = guard.GetState();
    ASSERT_NE(s, nullptr);

    Compiler c(s);
    const auto chunk = c.CompileFile("./syntax/test_binop_order4.lua", {true}).chunk;
    ASSERT_NE(chunk, nullptr);

    auto dumpstr = chunk->Dump(0);
    LOG_INFO(s, "test", "{}", dumpstr);

    const auto wantstr = ""
                         "(block)[1:1]\n"
                         "  (assign)[1:3]\n"
                         "    (varlist)[1:1]\n"
                         "      (var)[1:1]\n"
                         "        type: simple\n"
                         "        name: a\n"
                         "    (explist)[1:5]\n"
                         "      (exp)[1:5]\n"
                         "        type: binop\n"
                         "        value: \n"
                         "        (exp)[1:5]\n"
                         "          type: binop\n"
                         "          value: \n"
                         "          (exp)[1:5]\n"
                         "            type: prefixexp\n"
                         "            value: \n"
                         "            (prefixexp)[1:5]\n"
                         "              type: var\n"
                         "              (var)[1:5]\n"
                         "                type: simple\n"
                         "                name: a\n"
                         "          (binop)[1:7]\n"
                         "            op: LESS\n"
                         "          (exp)[1:9]\n"
                         "            type: prefixexp\n"
                         "            value: \n"
                         "            (prefixexp)[1:9]\n"
                         "              type: var\n"
                         "              (var)[1:9]\n"
                         "                type: simple\n"
                         "                name: y\n"
                         "        (binop)[1:11]\n"
                         "          op: AND\n"
                         "        (exp)[1:15]\n"
                         "          type: binop\n"
                         "          value: \n"
                         "          (exp)[1:15]\n"
                         "            type: prefixexp\n"
                         "            value: \n"
                         "            (prefixexp)[1:15]\n"
                         "              type: var\n"
                         "              (var)[1:15]\n"
                         "                type: simple\n"
                         "                name: y\n"
                         "          (binop)[1:17]\n"
                         "            op: LESS_EQUAL\n"
                         "          (exp)[1:20]\n"
                         "            type: prefixexp\n"
                         "            value: \n"
                         "            (prefixexp)[1:20]\n"
                         "              type: var\n"
                         "              (var)[1:20]\n"
                         "                type: simple\n"
                         "                name: z\n";

    ASSERT_EQ(dumpstr, wantstr);
}

TEST(syntax_tree, test_binop_order5) {
    const FakeluaStateGuard guard;
    const auto s = guard.GetState();
    ASSERT_NE(s, nullptr);

    Compiler c(s);
    const auto chunk = c.CompileFile("./syntax/test_binop_order5.lua", {true}).chunk;
    ASSERT_NE(chunk, nullptr);

    auto dumpstr = chunk->Dump(0);
    LOG_INFO(s, "test", "{}", dumpstr);

    const auto wantstr = ""
                         "(block)[1:1]\n"
                         "  (assign)[1:3]\n"
                         "    (varlist)[1:1]\n"
                         "      (var)[1:1]\n"
                         "        type: simple\n"
                         "        name: a\n"
                         "    (explist)[1:5]\n"
                         "      (exp)[1:5]\n"
                         "        type: unop\n"
                         "        value: \n"
                         "        (unop)[1:5]\n"
                         "          op: MINUS\n"
                         "        (exp)[1:6]\n"
                         "          type: binop\n"
                         "          value: \n"
                         "          (exp)[1:6]\n"
                         "            type: prefixexp\n"
                         "            value: \n"
                         "            (prefixexp)[1:6]\n"
                         "              type: var\n"
                         "              (var)[1:6]\n"
                         "                type: simple\n"
                         "                name: x\n"
                         "          (binop)[1:8]\n"
                         "            op: POW\n"
                         "          (exp)[1:10]\n"
                         "            type: number\n"
                         "            value: 2\n";

    ASSERT_EQ(dumpstr, wantstr);
}

TEST(syntax_tree, test_binop_order6) {
    const FakeluaStateGuard guard;
    const auto s = guard.GetState();
    ASSERT_NE(s, nullptr);

    Compiler c(s);
    const auto chunk = c.CompileFile("./syntax/test_binop_order6.lua", {true}).chunk;
    ASSERT_NE(chunk, nullptr);

    auto dumpstr = chunk->Dump(0);
    LOG_INFO(s, "test", "{}", dumpstr);

    const auto wantstr = ""
                         "(block)[1:1]\n"
                         "  (assign)[1:3]\n"
                         "    (varlist)[1:1]\n"
                         "      (var)[1:1]\n"
                         "        type: simple\n"
                         "        name: a\n"
                         "    (explist)[1:5]\n"
                         "      (exp)[1:5]\n"
                         "        type: binop\n"
                         "        value: \n"
                         "        (exp)[1:5]\n"
                         "          type: prefixexp\n"
                         "          value: \n"
                         "          (prefixexp)[1:5]\n"
                         "            type: var\n"
                         "            (var)[1:5]\n"
                         "              type: simple\n"
                         "              name: x\n"
                         "        (binop)[1:7]\n"
                         "          op: POW\n"
                         "        (exp)[1:9]\n"
                         "          type: binop\n"
                         "          value: \n"
                         "          (exp)[1:9]\n"
                         "            type: prefixexp\n"
                         "            value: \n"
                         "            (prefixexp)[1:9]\n"
                         "              type: var\n"
                         "              (var)[1:9]\n"
                         "                type: simple\n"
                         "                name: y\n"
                         "          (binop)[1:11]\n"
                         "            op: POW\n"
                         "          (exp)[1:13]\n"
                         "            type: prefixexp\n"
                         "            value: \n"
                         "            (prefixexp)[1:13]\n"
                         "              type: var\n"
                         "              (var)[1:13]\n"
                         "                type: simple\n"
                         "                name: z\n";

    ASSERT_EQ(dumpstr, wantstr);
}

TEST(syntax_tree, test_empty) {
    const FakeluaStateGuard guard;
    const auto s = guard.GetState();
    ASSERT_NE(s, nullptr);

    Compiler c(s);
    const auto chunk = c.CompileFile("./syntax/test_empty.lua", {true}).chunk;
    ASSERT_NE(chunk, nullptr);

    auto dumpstr = chunk->Dump(0);
    LOG_INFO(s, "test", "{}", dumpstr);

    const auto wantstr = "(block)[1:1]\n"
                         "  (empty)[1:1]\n"
                         "  (empty)[2:1]\n"
                         "  (empty)[3:1]\n";

    ASSERT_EQ(dumpstr, wantstr);
}

// compiler.cpp line 46: parse failure throws when the Lua source is syntactically invalid.
TEST(syntax_tree, parse_failure_throws) {
    const FakeluaStateGuard guard;
    const auto s = guard.GetState();
    ASSERT_NE(s, nullptr);

    Compiler c(s);
    EXPECT_THROW(c.CompileString(ReadLuaSource("./syntax/test_syntax_invalid_function_name_character.lua"), {}), std::exception);
}

// preprocessor.cpp line 81: var count != exp count in assignment.
TEST(syntax_tree, preprocess_assign_count_mismatch) {
    const FakeluaStateGuard guard;
    const auto s = guard.GetState();
    ASSERT_NE(s, nullptr);

    Compiler c(s);
    EXPECT_THROW(c.CompileString(ReadLuaSource("./syntax/test_syntax_assign_var_exp_count_mismatch.lua"), {}), std::exception);
}

// preprocessor.cpp line 246: colon method definition is not supported.
TEST(syntax_tree, preprocess_colon_method_unsupported) {
    const FakeluaStateGuard guard;
    const auto s = guard.GetState();
    ASSERT_NE(s, nullptr);

    Compiler c(s);
    EXPECT_THROW(c.CompileString(ReadLuaSource("./syntax/test_syntax_colon_method_definition.lua"), {}), std::exception);
}

// preprocessor.cpp line 250: multi-part function name is not supported.
TEST(syntax_tree, preprocess_multipart_funcname_unsupported) {
    const FakeluaStateGuard guard;
    const auto s = guard.GetState();
    ASSERT_NE(s, nullptr);

    Compiler c(s);
    EXPECT_THROW(c.CompileString(ReadLuaSource("./syntax/test_syntax_multipart_function_name.lua"), {}), std::exception);
}

// 原生函数出现在值位置（非直接调用位）必须在编译期明确报错。
// fakelua 按名字派发原生调用，原生函数不是一等值；此前这类代码放行到运行时才以
// "attempt to call/index a non-function/table value" 失败，位置与原因都有误导性。
namespace {

void ExpectNativeValueError(Compiler &c, const std::string &script, const std::string &expect_substr) {
    try {
        c.CompileString(script, {});
        FAIL() << "expected CompileString to throw for: " << script;
    } catch (const std::exception &e) {
        const std::string msg = e.what();
        EXPECT_NE(msg.find(expect_substr), std::string::npos) << msg;
        EXPECT_NE(msg.find("cannot be used as a value"), std::string::npos) << msg;
    }
}

}// namespace

TEST(syntax_tree, semantic_native_function_as_value_simple_name) {
    const FakeluaStateGuard guard;
    const auto s = guard.GetState();
    ASSERT_NE(s, nullptr);

    Compiler c(s);
    // 裸原生名（type/print/pairs/next ...）
    ExpectNativeValueError(c, ReadLuaSource("./syntax/test_syntax_native_type_as_value.lua"), "native function 'type'");
    ExpectNativeValueError(c, ReadLuaSource("./syntax/test_syntax_native_next_as_value.lua"), "native function 'next'");
    // 传给 pcall 的常见写法
    ExpectNativeValueError(c, ReadLuaSource("./syntax/test_syntax_native_print_passed_to_pcall.lua"), "native function 'print'");
}

TEST(syntax_tree, semantic_native_function_as_value_dotted) {
    const FakeluaStateGuard guard;
    const auto s = guard.GetState();
    ASSERT_NE(s, nullptr);

    Compiler c(s);
    // 点号原生库函数：local f = table.concat / pcall(table.concat, t) / { cb = string.format }
    ExpectNativeValueError(c, ReadLuaSource("./syntax/test_syntax_native_table_concat_as_value.lua"), "native function 'table.concat'");
    ExpectNativeValueError(c, ReadLuaSource("./syntax/test_syntax_native_table_concat_passed_to_pcall.lua"), "native function 'table.concat'");
    ExpectNativeValueError(c, ReadLuaSource("./syntax/test_syntax_native_string_format_in_table.lua"), "native function 'string.format'");
    ExpectNativeValueError(c, ReadLuaSource("./syntax/test_syntax_native_math_floor_as_value.lua"), "native function 'math.floor'");
}

// 值位置检查不能误伤合法写法：局部表字段、局部遮蔽原生名、模块常量、直接调用、冒号调用。
TEST(syntax_tree, semantic_native_function_value_position_allows_legit_uses) {
    const FakeluaStateGuard guard;
    const auto s = guard.GetState();
    ASSERT_NE(s, nullptr);

    Compiler c(s);
    // 局部表的字段函数（根名是局部变量，走普通字段访问）
    EXPECT_NO_THROW(c.CompileString(ReadLuaSource("./syntax/test_syntax_local_table_field_function_as_value.lua"),
                                    {}));
    // local 遮蔽原生函数名
    EXPECT_NO_THROW(c.CompileString(ReadLuaSource("./syntax/test_syntax_local_shadows_native_type.lua"), {}));
    // 模块常量（math.pi / string.charpattern 等不在原生函数注册表里）
    EXPECT_NO_THROW(c.CompileString(ReadLuaSource("./syntax/test_syntax_module_constant_math_pi.lua"), {}));
    EXPECT_NO_THROW(c.CompileString(ReadLuaSource("./syntax/test_syntax_module_constant_string_charpattern.lua"), {}));
    // 直接调用位（含点号链与字符串冒号方法）
    EXPECT_NO_THROW(c.CompileString(ReadLuaSource("./syntax/test_syntax_direct_call_table_concat.lua"), {}));
    EXPECT_NO_THROW(c.CompileString(ReadLuaSource("./syntax/test_syntax_string_colon_method_call.lua"), {}));
    EXPECT_NO_THROW(c.CompileString(ReadLuaSource("./syntax/test_syntax_direct_call_print.lua"), {}));
}

// Covers SyntaxTreeTypeToString for all enum values (syntax_tree.h lines 55-128).
// Only ONE trailing field separator is allowed, and only inside a table constructor.
// Repeating a separator must stay a syntax error, same as Lua 5.4.
TEST(syntax_tree, constructor_repeated_separator_rejected) {
    const FakeluaStateGuard guard;
    const auto s = guard.GetState();
    ASSERT_NE(s, nullptr);

    {
        Compiler c(s);
        EXPECT_THROW(c.CompileString(ReadLuaSource("./syntax/test_syntax_constructor_repeated_comma.lua"), {}), std::exception);
    }
    {
        Compiler c(s);
        EXPECT_THROW(c.CompileString(ReadLuaSource("./syntax/test_syntax_constructor_leading_comma_only.lua"), {}), std::exception);
    }
    {
        Compiler c(s);
        EXPECT_THROW(c.CompileString(ReadLuaSource("./syntax/test_syntax_constructor_leading_comma_before_value.lua"), {}), std::exception);
    }
    {
        Compiler c(s);
        EXPECT_THROW(c.CompileString(ReadLuaSource("./syntax/test_syntax_constructor_semicolon_then_comma.lua"), {}), std::exception);
    }
    {
        Compiler c(s);
        EXPECT_THROW(c.CompileString(ReadLuaSource("./syntax/test_syntax_constructor_repeated_comma_after_semicolon.lua"), {}), std::exception);
    }
}

// A trailing separator is legal ONLY in a table constructor: call arguments,
// parameter lists and return lists must still reject it.
TEST(syntax_tree, trailing_separator_outside_constructor_rejected) {
    const FakeluaStateGuard guard;
    const auto s = guard.GetState();
    ASSERT_NE(s, nullptr);

    {
        Compiler c(s);
        EXPECT_THROW(c.CompileString(ReadLuaSource("./syntax/test_syntax_trailing_comma_in_call_arguments.lua"), {}), std::exception);
    }
    {
        Compiler c(s);
        EXPECT_THROW(c.CompileString(ReadLuaSource("./syntax/test_syntax_trailing_comma_in_parameter_list.lua"), {}), std::exception);
    }
    {
        Compiler c(s);
        EXPECT_THROW(c.CompileString(ReadLuaSource("./syntax/test_syntax_trailing_comma_in_return_list.lua"), {}), std::exception);
    }
}

TEST(syntax_tree, SyntaxTreeTypeToString) {
    ASSERT_EQ(SyntaxTreeTypeToString(SyntaxTreeType::None), "None");
    ASSERT_EQ(SyntaxTreeTypeToString(SyntaxTreeType::Empty), "Empty");
    ASSERT_EQ(SyntaxTreeTypeToString(SyntaxTreeType::Block), "Block");
    ASSERT_EQ(SyntaxTreeTypeToString(SyntaxTreeType::Label), "Label");
    ASSERT_EQ(SyntaxTreeTypeToString(SyntaxTreeType::Return), "Return");
    ASSERT_EQ(SyntaxTreeTypeToString(SyntaxTreeType::Assign), "Assign");
    ASSERT_EQ(SyntaxTreeTypeToString(SyntaxTreeType::VarList), "VarList");
    ASSERT_EQ(SyntaxTreeTypeToString(SyntaxTreeType::ExpList), "ExpList");
    ASSERT_EQ(SyntaxTreeTypeToString(SyntaxTreeType::Var), "Var");
    ASSERT_EQ(SyntaxTreeTypeToString(SyntaxTreeType::FunctionCall), "FunctionCall");
    ASSERT_EQ(SyntaxTreeTypeToString(SyntaxTreeType::TableConstructor), "TableConstructor");
    ASSERT_EQ(SyntaxTreeTypeToString(SyntaxTreeType::FieldList), "FieldList");
    ASSERT_EQ(SyntaxTreeTypeToString(SyntaxTreeType::Field), "Field");
    ASSERT_EQ(SyntaxTreeTypeToString(SyntaxTreeType::Break), "Break");
    ASSERT_EQ(SyntaxTreeTypeToString(SyntaxTreeType::Goto), "Goto");
    ASSERT_EQ(SyntaxTreeTypeToString(SyntaxTreeType::While), "While");
    ASSERT_EQ(SyntaxTreeTypeToString(SyntaxTreeType::Repeat), "Repeat");
    ASSERT_EQ(SyntaxTreeTypeToString(SyntaxTreeType::If), "If");
    ASSERT_EQ(SyntaxTreeTypeToString(SyntaxTreeType::ElseIfList), "ElseIfList");
    ASSERT_EQ(SyntaxTreeTypeToString(SyntaxTreeType::ForLoop), "ForLoop");
    ASSERT_EQ(SyntaxTreeTypeToString(SyntaxTreeType::ForIn), "ForIn");
    ASSERT_EQ(SyntaxTreeTypeToString(SyntaxTreeType::NameList), "NameList");
    ASSERT_EQ(SyntaxTreeTypeToString(SyntaxTreeType::Function), "Function");
    ASSERT_EQ(SyntaxTreeTypeToString(SyntaxTreeType::FuncNameList), "FuncNameList");
    ASSERT_EQ(SyntaxTreeTypeToString(SyntaxTreeType::FuncName), "FuncName");
    ASSERT_EQ(SyntaxTreeTypeToString(SyntaxTreeType::FuncBody), "FuncBody");
    ASSERT_EQ(SyntaxTreeTypeToString(SyntaxTreeType::FunctionDef), "FunctionDef");
    ASSERT_EQ(SyntaxTreeTypeToString(SyntaxTreeType::ParList), "ParList");
    ASSERT_EQ(SyntaxTreeTypeToString(SyntaxTreeType::LocalFunction), "LocalFunction");
    ASSERT_EQ(SyntaxTreeTypeToString(SyntaxTreeType::LocalVar), "LocalVar");
    ASSERT_EQ(SyntaxTreeTypeToString(SyntaxTreeType::Exp), "Exp");
    ASSERT_EQ(SyntaxTreeTypeToString(SyntaxTreeType::Binop), "Binop");
    ASSERT_EQ(SyntaxTreeTypeToString(SyntaxTreeType::Unop), "Unop");
    ASSERT_EQ(SyntaxTreeTypeToString(SyntaxTreeType::Args), "Args");
    ASSERT_EQ(SyntaxTreeTypeToString(SyntaxTreeType::PrefixExp), "PrefixExp");
}

namespace {

yy::location StCovLoc() {
    return yy::location();
}

SyntaxTreeInterfacePtr StCovMakeNumberExp(const std::string &v) {
    auto e = std::make_shared<SyntaxTreeExp>(StCovLoc());
    e->SetExpKind(ExpKind::kNumber);
    e->SetValue(v);
    return e;
}

SyntaxTreeInterfacePtr StCovMakeSimpleVar(const std::string &name) {
    auto v = std::make_shared<SyntaxTreeVar>(StCovLoc());
    v->SetVarKind(VarKind::kSimple);
    v->SetName(name);
    return v;
}

SyntaxTreeInterfacePtr StCovMakePrefixVar(const std::string &name) {
    auto pe = std::make_shared<SyntaxTreePrefixexp>(StCovLoc());
    pe->SetPrefixKind(PrefixExpKind::kVar);
    pe->SetValue(StCovMakeSimpleVar(name));
    return pe;
}

}// namespace

TEST(syntax_tree, getters_setters_coverage) {
    auto empty = std::make_shared<SyntaxTreeEmpty>(StCovLoc());
    EXPECT_EQ(empty->Type(), SyntaxTreeType::Empty);
    EXPECT_FALSE(empty->Dump(1).empty());
    empty->SetLoc(StCovLoc());
    (void) empty->Loc();

    auto label = std::make_shared<SyntaxTreeLabel>(StCovLoc());
    label->SetName("L");
    EXPECT_EQ(label->GetName(), "L");
    EXPECT_EQ(label->Type(), SyntaxTreeType::Label);

    auto ret = std::make_shared<SyntaxTreeReturn>(StCovLoc());
    auto el = std::make_shared<SyntaxTreeExplist>(StCovLoc());
    ret->SetExplist(el);
    EXPECT_EQ(ret->Explist(), el);

    auto assign = std::make_shared<SyntaxTreeAssign>(StCovLoc());
    auto vl = std::make_shared<SyntaxTreeVarlist>(StCovLoc());
    assign->SetVarlist(vl);
    assign->SetExplist(el);
    EXPECT_EQ(assign->Varlist(), vl);
    EXPECT_EQ(assign->Explist(), el);
    vl->AddVar(StCovMakeSimpleVar("a"));
    EXPECT_EQ(vl->Vars().size(), 1u);
    el->AddExp(StCovMakeNumberExp("1"));
    EXPECT_EQ(el->Exps().size(), 1u);

    auto var = std::make_shared<SyntaxTreeVar>(StCovLoc());
    var->SetName("t");
    var->SetVarKind(VarKind::kDot);
    auto pe = StCovMakePrefixVar("obj");
    var->SetPrefixexp(pe);
    var->SetExp(StCovMakeNumberExp("1"));
    EXPECT_EQ(var->GetName(), "t");
    EXPECT_EQ(var->GetPrefixexp(), pe);
    EXPECT_NE(var->GetExp(), nullptr);
    EXPECT_EQ(var->GetVarKind(), VarKind::kDot);
    // const overloads
    const SyntaxTreeVar &cvar = *var;
    EXPECT_EQ(cvar.GetName(), "t");
    EXPECT_EQ(cvar.GetPrefixexp(), pe);
    EXPECT_NE(cvar.GetExp(), nullptr);

    auto fc = std::make_shared<SyntaxTreeFunctioncall>(StCovLoc());
    fc->SetPrefixexp(pe);
    auto args = std::make_shared<SyntaxTreeArgs>(StCovLoc());
    args->SetArgsKind(ArgsKind::kExpList);
    args->SetExplist(el);
    fc->SetArgs(args);
    fc->SetName("m");
    EXPECT_EQ(fc->prefixexp(), pe);
    EXPECT_EQ(fc->Args(), args);
    EXPECT_EQ(fc->Name(), "m");

    auto tc = std::make_shared<SyntaxTreeTableconstructor>(StCovLoc());
    auto fl = std::make_shared<SyntaxTreeFieldlist>(StCovLoc());
    auto field = std::make_shared<SyntaxTreeField>(StCovLoc());
    field->SetKey(StCovMakeNumberExp("1"));
    field->SetValue(StCovMakeNumberExp("2"));
    field->SetName("k");
    field->SetFieldKind(FieldKind::kObject);
    EXPECT_NE(field->Key(), nullptr);
    EXPECT_NE(field->Value(), nullptr);
    EXPECT_EQ(field->Name(), "k");
    EXPECT_EQ(field->GetFieldKind(), FieldKind::kObject);
    fl->AddField(field);
    EXPECT_EQ(fl->Fields().size(), 1u);
    tc->SetFieldlist(fl);
    EXPECT_EQ(tc->Fieldlist(), fl);

    auto brk = std::make_shared<SyntaxTreeBreak>(StCovLoc());
    EXPECT_EQ(brk->Type(), SyntaxTreeType::Break);
    auto gt = std::make_shared<SyntaxTreeGoto>(StCovLoc());
    gt->SetLabel("L");
    EXPECT_EQ(gt->GetLabel(), "L");

    auto wh = std::make_shared<SyntaxTreeWhile>(StCovLoc());
    wh->SetExp(StCovMakeNumberExp("1"));
    wh->SetBlock(std::make_shared<SyntaxTreeBlock>(StCovLoc()));
    EXPECT_NE(wh->Exp(), nullptr);
    EXPECT_NE(wh->Block(), nullptr);

    auto rp = std::make_shared<SyntaxTreeRepeat>(StCovLoc());
    rp->SetBlock(std::make_shared<SyntaxTreeBlock>(StCovLoc()));
    rp->SetExp(StCovMakeNumberExp("1"));
    EXPECT_NE(rp->Block(), nullptr);
    EXPECT_NE(rp->Exp(), nullptr);

    auto iff = std::make_shared<SyntaxTreeIf>(StCovLoc());
    iff->SetExp(StCovMakeNumberExp("1"));
    iff->SetBlock(std::make_shared<SyntaxTreeBlock>(StCovLoc()));
    iff->SetElseiflist(std::make_shared<SyntaxTreeElseiflist>(StCovLoc()));
    iff->SetElseBlock(std::make_shared<SyntaxTreeBlock>(StCovLoc()));
    EXPECT_NE(iff->Exp(), nullptr);
    EXPECT_NE(iff->Block(), nullptr);
    EXPECT_NE(iff->ElseIfs(), nullptr);
    EXPECT_NE(iff->ElseBlock(), nullptr);

    EXPECT_EQ(SyntaxTreeTypeToString(static_cast<SyntaxTreeType>(999)), "UNKNOWN");
}

TEST(syntax_tree, semantic_collect_returns_all_shapes) {
    FakeluaStateGuard guard;
    auto *s = guard.GetState();
    Compiler c(s);
    // skip_jit: parse-only so file-level control flow is allowed for CollectReturns coverage.
    const std::string src = ReadLuaSource("./syntax/test_syntax_collect_returns_all_shapes.lua");
    auto pr = c.CompileString(src, {true});
    ASSERT_NE(pr.chunk, nullptr);
    SemanticAnalysis sa(s);
    std::vector<SyntaxTreeInterfacePtr> returns;
    sa.CollectReturnsForBlock(pr.chunk, returns);
    EXPECT_GE(returns.size(), 5u);
    // Descend into function bodies via Function/LocalFunction case (no nested returns collected).
    for (const auto &stmt: std::dynamic_pointer_cast<SyntaxTreeBlock>(pr.chunk)->Stmts()) {
        if (stmt->Type() == SyntaxTreeType::Function || stmt->Type() == SyntaxTreeType::LocalFunction) {
            sa.CollectReturnsForBlock(stmt, returns);
        }
    }
    // nullptr early-return
    sa.CollectReturnsForBlock(nullptr, returns);
    // non-statement node error path
    auto exp = std::make_shared<SyntaxTreeExp>(yy::location());
    exp->SetExpKind(ExpKind::kNumber);
    exp->SetValue("1");
    EXPECT_THROW(sa.CollectReturnsForBlock(exp, returns), std::exception);
}

TEST(syntax_tree, unfinished_short_string_reports_reason_and_location) {
    FakeluaStateGuard state;
    CompileConfig cfg;
    cfg.skip_jit = true;
    for (const auto &source: {ReadLuaSource("./syntax/test_syntax_unfinished_double_quoted_string.lua"), ReadLuaSource("./syntax/test_syntax_unfinished_single_quoted_string.lua")}) {
        try {
            CompileString(state.GetState(), source, cfg);
            ADD_FAILURE() << "expected unfinished string";
        } catch (const FakeluaException &e) {
            EXPECT_NE(e.Msg().find("unfinished string"), std::string::npos) << e.what();
            EXPECT_NE(e.Loc().find(":1.15"), std::string::npos) << e.what();
        }
    }
}

TEST(syntax_tree, syntax_location_after_multiline_string) {
    FakeluaStateGuard state;
    CompileConfig cfg;
    cfg.skip_jit = true;
    for (const auto &newline: {"\n", "\r\n", "\r", "\n\r"}) {
        std::string source = ReadLuaSource("./syntax/test_syntax_location_after_multiline_string.lua");
        for (size_t pos = 0; (pos = source.find('\n', pos)) != std::string::npos;) {
            source.replace(pos, 1, newline);
            pos += std::string(newline).size();
        }
        try {
            CompileString(state.GetState(), source, cfg);
            ADD_FAILURE() << "expected unexpected parenthesis";
        } catch (const FakeluaException &e) {
            EXPECT_NE(e.Loc().find(":4.16"), std::string::npos) << e.what();
        }
    }
}

TEST(syntax_tree, syntax_location_counts_lua_line_endings) {
    FakeluaStateGuard state;
    CompileConfig cfg;
    cfg.skip_jit = true;
    for (const auto &newline: {"\n", "\r\n", "\r", "\n\r"}) {
        std::string source = ReadLuaSource("./syntax/test_syntax_location_counts_line_endings.lua");
        for (size_t pos = 0; (pos = source.find('\n', pos)) != std::string::npos;) {
            source.replace(pos, 1, newline);
            pos += std::string(newline).size();
        }
        try {
            CompileString(state.GetState(), source, cfg);
            ADD_FAILURE() << "expected unexpected parenthesis";
        } catch (const FakeluaException &e) {
            EXPECT_NE(e.Loc().find(":3.19"), std::string::npos) << e.what();
        }
    }
}
