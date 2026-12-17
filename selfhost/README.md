# fakelua 自举（self-hosting）

用 fakelua 自己的 Lua 子集从头实现 fakelua 编译前端，最终编译器本身由
AOT 产出（`flua --aot_out=<exe> compiler.lua`）。

## 路线

- **种子**：现有 C++ 实现编译出的 `flua`（v0）。**保留 C++ 前端作为种子**：
  默认 `flua` 路径不替换、flex/bison/语义分析/代码生成不删除；自举产物是
  并行存在的一条可分发编译路径，种子负责把它“编译出生”。
- **Stage 1（已完成）**：纯 Lua 词法分析器 `lexer.lua`，与 `src/compile/flex/scanner.l`
  逐 token 差分验证（`test_selfhost` / selfhost_lexer，对 `test/lua` 全语料比对种类/文本/起止行列/错误短语）。
- **Stage 2（已完成）**：纯 Lua 解析器 + 语义分析 + 代码生成（`compiler.lua`，单文件），
  输出与宿主运行时兼容的 C 翻译单元。种子编译出的编译器 exe 再编译自身，
  两代生成代码逐字节一致（`test_selfhost` / selfhost_compiler 不动点测试，静态构建启用）。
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
- **Stage 6（已完成）**：前端完全对标 + 纯 Lua 驱动。
  `compiler.lua` 补齐全部语言构造（goto/label 与种子同款校验、方法定义按种子
  规则拒绝块级命名函数、调用糖、return 尾分号、`...` 外层捕获、文件级常量
  求值与计数/重复/参数上限/寄存器峰值模拟、`<const>` 强制、kernel 模式、
  `_VERSION` 与 math/string/utf8 静态常量折叠、宿主符号 roots 裁剪），
  代码生成补齐数值守卫特化（双整回绕/双浮点快路径、未命中回退运行时 `Op*`）、
  math/string 原生调用内联（守卫 libm/运行时辅助 + 按名回退）、字面量键
  `FlGetTableInt/StrId` 快速路径。验收为 `test_selfhost` / selfhost_parity：全部
  `test/lua` 语料在同一全新 State 环境下与种子 `CompileFile` 的接受/拒绝
  结论及错误类别逐文件一致。编译器运行时（驱动）改为纯 Lua：`init` 完成
  打开文件、解析、生成 C、写胶水、`os.execute` 调用 gcc/g++（或
  `--toolchain=tcc` 时以 tcc 编译 prog.c）编译链接出可执行文件；
  运行时头内嵌进 `compiler.lua`（分块字符串，`gen_embedded_runtime.lua`
  生成，缺省免文件、显式传参优先），干净室额外验证内嵌/文件两条路径输出一致。

## 后续（不删除种子）

未移植的部分是种子 TypeInferencer 的 per-function 数学参数 spec 克隆与
表结构 spec 类型生成（生成代码形态与种子不同，语义/错误行为已对标；
表达式级守卫特化已覆盖主要热路径）。继续补这部分与全语料行为差分前，
默认 `flua` 前端保持 C++ 种子不变。自举范围是编译前端：生成的程序与编译器
本身仍链接 `libfakelua.a` 的 State/VM/解释器核心作为宿主运行时，那是种子
核心的一部分，不在纯 Lua 化范围内。

## 约束

`lexer.lua` 只使用 fakelua 语言子集（文件级只有声明、无元表、严格实参个数、
无隐式全局），且不依赖任何可选 native 模块（仅用核心 string/table/basic），
保证在 `FAKELUA_MINIMAL=ON` 构建下同样可运行。

`compiler.lua` 入口参数走命令行（`os.argc()` / `os.argv(i)`，由宿主 `State::SetProgramArgs` 注入）：
`compiler [options] <in.lua> <out.c> [glue-out] [runtime-hdr] [exe] [deps]`，
命名选项含 `--in` `--out` `--runtime-hdr` `--glue-out` `--exe` `--deps` `--mode`
`--version` `--symbols` `--toolchain` `--cc` `--cxx` `--workdir` `--keep-work` `--no-start-group`。
AOT 胶水（`cmd/main.cpp` 的 `kAotGlueMain` 与 `compiler.lua` 内模板，两份须同步）
调用 `SetProgramArgs`，不再写环境变量；包内 `bin/compiler` 直接把参数转给 `compiler_v1`。
种子 `flua` 跑 `compiler.lua` 时请用位置参数（`flua --once compiler.lua in.lua out.c ...`）：
宿主 gflags 会拦截未知 `--xxx` 命名选项；AOT 后的 `compiler_v1` 无 gflags，命名选项与位置参数均可。
运行时头缺省用内嵌副本（`src/compile/c_runtime_cov.h` 经
`gen_embedded_runtime.lua` 分块嵌入，16KB/块以避开 arena 单块上限；
`c_escape` 与种子 `EscapeCStringLiteral` 逐字节一致）。
