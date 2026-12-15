# fakelua 自举（self-hosting）

用 fakelua 自己的 Lua 子集从头实现 fakelua 编译前端，最终编译器本身由
AOT 产出（`flua --aot_out=<exe> compiler.lua`）。

## 路线

- **种子**：现有 C++ 实现编译出的 `flua`（v0）。
- **Stage 1（已完成）**：纯 Lua 词法分析器 `lexer.lua`，与 `src/compile/flex/scanner.l`
  逐 token 差分验证（`test_selfhost_lexer`，对 `test/lua` 全语料比对种类/文本/起止行列/错误短语）。
- **Stage 2（已完成）**：纯 Lua 解析器 + 语义分析 + 代码生成（`compiler.lua`，单文件），
  输出与宿主运行时兼容的 C 翻译单元。种子编译出的编译器 exe 再编译自身，
  两代生成代码逐字节一致（`test_selfhost_compiler` 不动点测试，静态构建启用）。
  代码生成走通用 CVar 路径，不含数学特化/表特化；不支持的构造（goto、方法定义、
  generic for 的非 pairs 迭代器等）明确报错，编译器源码本身避开这些用法。

## 约束

`lexer.lua` 只使用 fakelua 语言子集（文件级只有声明、无元表、严格实参个数、
无隐式全局），且不依赖任何可选 native 模块（仅用核心 string/table/basic），
保证在 `FAKELUA_MINIMAL=ON` 构建下同样可运行。
