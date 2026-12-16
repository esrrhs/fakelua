# fakelua 自举（self-hosting）

用 fakelua 自己的 Lua 子集从头实现 fakelua 编译前端，最终编译器本身由
AOT 产出（`flua --aot_out=<exe> compiler.lua`）。

## 路线

- **种子**：现有 C++ 实现编译出的 `flua`（v0）。**保留 C++ 前端作为种子**：
  默认 `flua` 路径不替换、flex/bison/语义分析/代码生成不删除；自举产物是
  并行存在的一条可分发编译路径，种子负责把它“编译出生”。
- **Stage 1（已完成）**：纯 Lua 词法分析器 `lexer.lua`，与 `src/compile/flex/scanner.l`
  逐 token 差分验证（`test_selfhost_lexer`，对 `test/lua` 全语料比对种类/文本/起止行列/错误短语）。
- **Stage 2（已完成）**：纯 Lua 解析器 + 语义分析 + 代码生成（`compiler.lua`，单文件），
  输出与宿主运行时兼容的 C 翻译单元。种子编译出的编译器 exe 再编译自身，
  两代生成代码逐字节一致（`test_selfhost_compiler` 不动点测试，静态构建启用）。
  代码生成走通用 CVar 路径，不含数学特化/表特化；不支持的构造（goto、方法定义、
  generic for 的非 pairs 迭代器等）明确报错，编译器源码本身避开这些用法。
- **Stage 3（已完成）**：打包文件夹 `package.sh <static-build-dir> <out-dir>`。
  用种子 `flua --aot_out` 产出 `bin/compiler_v1`，连同 `bin/compiler` 包装脚本
  （自动指向包内 `include/c_runtime_cov.h`）、`bin/build-program`/`bin/link-program`、
  `lib/*.a`（`libfakelua.a` + deps 清单全部归档的本地副本）、`src/` 头文件树、
  改写为包内相对路径的 `fakelua_aot_deps.txt`、`selfhost/compiler.lua` 源码副本
  与 `SEED.txt`（种子 commit + 产物哈希）装配成可整包搬迁的目录。
  全量构建的系统头目录（如 Boost）仍为绝对路径引用；`FAKELUA_MINIMAL=ON`
  的静态包全部本地化。
- **Stage 4（已完成）**：干净室重建 `clean_room_check.sh <package-dir>`。
  整包拷入隔离目录后只用包内工具：v1 编译包内 `compiler.lua` → C1，链包内
  依赖出 compiler_v2，v2 再编译同一源码 → C2，断言 C1/C2 与胶水逐字节一致；
  再用包内编译器编译样例程序（循环/表/闭包/字符串/argv）运行核对输出与退出码。
  全程不调用种子 `flua`、不读仓库构建树；包清单残留绝对 `LIBRARY` 路径即失败。
  `e2e_check.sh <static-build-dir>` 一键串起 Stage 3 + 4。
- **Stage 5（已完成）**：CI 发布产物 `.github/workflows/selfhost.yml`。
  静态 minimal 构建种子 → 跑 `e2e_check.sh` 门禁 → `package.sh` 打包 →
  上传 `fakelua-selfhost-dist.tar.gz` 产物。本地等价入口为 CTest 的
  `selfhost_package_cleanroom`（仅静态、非 Windows）。

## 后续（不删除种子）

用包内编译器对 `test/lua` 语料做行为差分，逐个补 `compiler.lua` 不支持的
构造与数学/表特化；在覆盖与性能达标前，默认 `flua` 前端保持 C++ 种子不变。
自举范围是编译前端：`libfakelua.a` 中的 State/VM/解释器核心作为宿主运行时保留。

## 约束

`lexer.lua` 只使用 fakelua 语言子集（文件级只有声明、无元表、严格实参个数、
无隐式全局），且不依赖任何可选 native 模块（仅用核心 string/table/basic），
保证在 `FAKELUA_MINIMAL=ON` 构建下同样可运行。

`compiler.lua` 入口参数走环境变量（种子语义分析不允许裸读 `flua.args` 变量）：
`SELFHOST_IN` / `SELFHOST_OUT` / `SELFHOST_RUNTIME_HDR` / `SELFHOST_GLUE_OUT`。
AOT 胶水（`cmd/main.cpp` 的 `kAotGlueMain` 与 `compiler.lua` 内模板，两份须同步）
同时把位置参数写入 `SELFHOST_ARGV_1..4` 环境变量，包内 `bin/compiler` 就用这层取参。
