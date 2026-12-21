# FakeLua 自举编译器（Self-Hosting）

[<img src="https://img.shields.io/github/actions/workflow/status/esrrhs/fakelua/selfhost.yml?branch=master&label=Selfhost">](https://github.com/esrrhs/fakelua/actions/workflows/selfhost.yml)
[<img src="https://img.shields.io/badge/self--hosted-Lua%20compiler-blue">](README.zh.md)

中文 | [English](README.md)

使用 FakeLua 自身的 Lua 子集实现的独立编译前端与驱动，按 `package` 模块组织在 `selfhost/src/` 下。通过 AOT 编译产出独立单文件可执行程序，输入支持单个 `.lua` 文件、多个文件或目录，可在洁净室环境中脱离仓库构建树完成自身编译并达到多代逐字节一致的固定点。

## 架构与边界

- **纯 Lua 编译前端与驱动（`selfhost/src/`）**：
  - 按职责拆分为多个 `package` 模块：`lexer`（词法）、`parser`（字符串转义解码与 AST）、`semantic`（作用域、`<const>`、`goto`/label、kernel 模式、常量折叠与上限检查）、`type_infer`（类型推导与特化分析）、`spec_emit`（表结构特化发射）、`table_spec`（表结构特化分析）、`native_emit`（原生类型与表特化 C 代码发射辅助）、`codegen`（C 代码生成）、`bc_gen`（`JIT_INTERP` 字节码生成）、`embedded_runtime`（内嵌 `c_runtime_cov.h`）、`driver`（CLI 解析、输入收集、胶水模板、GCC/TCC 链接与 `FLSDK001` SDK 处理）、`main`（编译入口与 `init`/`update`/`fini`）。跨模块调用通过 `package "Name"` 声明并以 `Name.fn(...)` 调用。
  - 完整实现词法、语法、语义校验（`<const>`、`goto`/label、`--mode=kernel`、文件级常量求值、参数/寄存器上限模拟、`_VERSION` 与 `math`/`string`/`utf8` 静态常量折叠、宿主符号裁剪等）。
  - 完整实现类型推导与优化代码生成：按函数参数数学特化克隆分发、表结构特化（`flua_spec_*`）、表达式级数值/表访问守卫快路径、`math`/`string` 原生调用内联、流式 C 代码生成，以及内嵌运行时头（缺省免外部头文件）。
  - 内置纯 Lua 编译驱动：负责读入源码、生成 C 与胶水代码，并调用 GCC 或内置 TCC 工具链编译链接为可执行文件。
- **多文件 / 目录 AOT（种子 `flua` 与自举编译器）**：
  - `flua --aot_out=<exe>` 支持单个 `.lua` 文件、多个 `.lua` 文件或目录（目录内的 `.lua` 按字典序收集）；自举编译器支持单个 `<in.lua>`、目录 `<in-dir>`，也支持重复传入 `--in`（文件或目录）。
  - 单输入时保留无前缀的 AOT 导出符号；多个翻译单元时，每个单元以单元序号前缀（`u0_`、`u1_`……）导出 `<prefix>__fakelua_bind`、`<prefix>__fakelua_aot_manifest` 与 `<prefix>__fakelua_aot_manifest_count`，生成的函数以 `static` 发射，因此不同单元定义同名函数也能正常链接。
  - 生成的胶水先对所有单元完成 bind 并注册全部清单，再依次执行各单元的 `__fakelua_init`，保证跨 `package` 调用能看到全部已注册函数；随后按 `main.init` / `main.update` / `main.fini` 生命周期运行。
  - 多个输入时，自举编译器在输出目录中为每个单元写出一个 `.c`；`link-program` 与 `build-program` 既接受单个 `.c`，也接受这样的目录。
- **C++ 引导种子（`flua`）**：
  - `src/compile/` 编译出的 C++ `flua` 作为引导种子与默认宿主前端保留，用于首次 AOT 产出 `compiler_v1`，同时作为差分测试基准。
- **C++ 核心运行时与外部插件**：
  - `libfakelua.a`（`state`/`var`/`interp`/`jit` 与核心标准库）作为共享宿主运行时，统一服务于种子 `flua`、自举编译器（`v1`/`v2`）和 AOT 用户程序。
  - Boost、libevent、OpenSSL 等可选第三方依赖模块以独立动态库插件（`lib/libfakelua_*.so`）形式在运行期按需 `dlopen` 加载，核心单可执行文件保持精简。
- **单可执行文件与内嵌 SDK**：
  - 种子 `flua` 与自举产出的 `compiler_v1`、`compiler_v2` 均为单可执行文件，末尾附带核心 SDK 载荷（`FLSDK001`，包含核心 `.a` 归档、头文件与依赖清单）。
  - 未指定 `--deps` 时，驱动自动从自身可执行文件解出内嵌 SDK 完成编译链接，且链接出的下一代可执行文件会自动继承同一 SDK 载荷。

## 验证与 CI

### 单元测试（`test/test_selfhost.cpp`）

| 测试用例 | 验证内容 |
|------|------|
| `selfhost_lexer.tokenize_matches_flexer_on_corpus` | `test/lua` 全语料逐 token（种类、文本、起止行列、错误短语）词法差分 |
| `selfhost_parity.corpus_matches_seed_frontend` | `test/lua` 全语料与种子前端接受/拒绝结论及错误类别一致性 |
| `selfhost_parity.corpus_runtime_seed_vs_selfhost` | `test/lua` 全语料（1,084 文件零排除）运行期结果差分 |
| `selfhost_spec.math_param_clones_emit_and_run` | 按函数参数数学特化克隆的代码生成与运行结果校验 |
| `selfhost_spec.table_struct_spec_emit_and_run` | 表结构特化（`flua_spec_*`）的代码生成与运行结果校验 |
| `selfhost_compiler.byte_identical_fixed_point` | 多文件 `selfhost/src/` 编译器多代自举（`v1 -> v2`）各单元 C 文件与胶水代码逐字节一致固定点 |
| `selfhost_compiler.multifile_directory_aot_and_cross_package` | 种子 `flua --aot_out` 与自举编译器（目录输入与重复 `--in`）的多文件 / 目录 AOT，校验跨 `package` 调用与不同单元中的同名函数 |

### 打包、洁净室与 CI

- **打包（`selfhost/package.sh <static-build-dir> <out-dir>`）**：基于静态构建目录（`-DFAKELUA_BUILD_SHARED=OFF`）用种子 `flua` AOT 产出 `bin/compiler_v1`，装配可整包搬迁的自举发行目录。
- **洁净室验证（`selfhost/clean_room_check.sh <package-dir> [work-dir]`）**：将发行包复制到隔离目录，验证：
  - 单文件 `compiler_v1` 独立置于空目录（无 `lib/`）即可编译自身并经内嵌 SDK 链接出 `compiler_v2`；
  - `v1 -> v2 -> v3` 生成的 C 代码与胶水代码逐字节一致；
  - 内嵌运行时头与外部头文件两条路径输出逐字节一致；
  - 包内编译器编译并运行样例程序输出与退出码正确，且依赖清单不含绝对 `LIBRARY` 路径。
- **一键端到端验证（`selfhost/e2e_check.sh <static-build-dir> [work-dir]`）**：串联 `package.sh` 与 `clean_room_check.sh`，对应 CTest 用例 `selfhost_package_cleanroom`（静态非 Windows 构建启用）。
- **CI 门禁（`.github/workflows/selfhost.yml`）**：静态构建种子 `flua` 与 `unit_tests` → 运行 `selfhost/e2e_check.sh` → 运行 `selfhost_*` 单测 → 以洁净室 `compiler_v2` 驱动运行完整 `unit_tests` → 打包并上传 `fakelua-selfhost-dist.tar.gz` 产物。

### 自举编译器驱动完整 `unit_tests`

- 设置 `FAKELUA_SELFHOST_COMPILER=<path/to/compiler_v2>` 后，`Compiler::CompileFile` / `CompileString` 把每次编译发送给常驻的 `compiler_v2 --worker` 进程（POSIX）。TCC/GCC JIT 通过 AOT 清单加载自举编译器生成的 C 代码；`JIT_INTERP` 加载 `bc_gen.lua` 生成的 `FLBC0001` 字节码。宿主注册的 native 函数与模块根以符号表形式传入。编译过程不会回退到 C++ 种子前端。`skip_jit` 请求只解析源码并返回语法树，因此仍走种子前端。该模式不支持 Windows。
- 自举编译器生成与 C++ 种子 `CGen` 一致的原生类型 C 代码：原生 `int64_t` / `double` / `bool` 局部变量与表达式、原生算术、比较、控制流与数值 `for` 循环、数学参数特化克隆体的原生函数体（非数值实参时分派到通用 `__dyn` 克隆体），以及表结构特化。
- CI 运行仅排除 `selfhost_*` 测试（它们会自行构建并运行自举编译器，已用种子前端单独运行）；其余全部 `unit_tests` 用例（包括全部 `infer.*` 用例）均由 `compiler_v2` 驱动运行。
- 本地运行（在 `test/lua` 的副本中）：
  ```bash
  bash selfhost/e2e_check.sh build /tmp/selfhost-e2e
  cp -R test/lua /tmp/selfhost-test-lua && cd /tmp/selfhost-test-lua
  FAKELUA_HOME=<repo> FAKELUA_SELFHOST_COMPILER=/tmp/selfhost-e2e/clean/compiler_v2 <repo>/build/bin/unit_tests
  ```

## 打包产物布局

```text
<dist>/
├── bin/
│   ├── flua              # 种子单 exe（末尾内嵌核心 SDK：FLSDK001）
│   ├── compiler_v1       # 自举编译器单 exe（同样内嵌核心 SDK）
│   ├── compiler          # 包装脚本（配置 FAKELUA_MODULE_PATH 并转发 CLI 参数）
│   ├── build-program     # Lua 文件或目录 -> 独立可执行文件便捷脚本
│   └── link-program      # prog.c（或各单元 .c 所在目录）+ glue.cpp -> 可执行文件链接脚本
├── include/              # c_runtime_cov.h、fakelua.h
├── src/                  # 胶水编译所需头文件树
├── generated/            # 构建期生成头文件（如有）
├── third_party/          # libtcc.h / tinycc_include 等核心构建期头文件（如有）
├── lib/
│   ├── *.a               # 核心静态库归档（libfakelua.a、libtcc.a 等）
│   └── libfakelua_*.so   # 可选外部原生模块插件（按需 dlopen）
├── fakelua_aot_deps.txt  # 相对路径本地依赖清单
├── selfhost/src/         # 自举编译器各模块源码副本
└── SEED.txt              # 种子 commit 与产物哈希记录
```

## 命令行用法与约束

### 调用方式

```bash
# 位置参数形式
compiler [options] <in.lua | in-dir> <out.c | out-dir> [glue-out] [runtime-hdr] [exe] [deps]

# 示例：仅生成 C 与胶水
compiler_v1 prog.lua prog.c prog_glue.cpp

# 示例：使用内嵌 SDK 直接编译链接为可执行文件（GCC / TCC）
compiler_v1 --in=prog.lua --out=prog.c --glue-out=prog_glue.cpp --exe=prog
compiler_v1 --toolchain=tcc --in=prog.lua --out=prog.c --glue-out=prog_glue.cpp --exe=prog

# 多文件 / 目录输入：在输出目录中为每个单元写出一个 .c
compiler_v1 src_dir out_dir out_glue.cpp
compiler_v1 --in=a.lua --in=b.lua --out=out_dir --glue-out=out_glue.cpp --exe=prog

# 种子 AOT：单个文件、多个文件或目录
flua --aot_out=prog src_dir
flua --aot_out=prog a.lua b.lua
```

直接运行脚本宿主与 `--aot_out` 用法：

```bash
# 直接运行单个脚本或目录（兼容种子 flua 命令行）
compiler_v1 script.lua [script-args...] [--once] [--jit_type=0|1|2] [--mode=default|kernel] [--debug] [--log_level=0..6]
compiler_v1 app_dir/ --jit_type=2 --once

# AOT 编译出独立可执行文件（兼容 flua --aot_out）
compiler_v1 --aot_out=prog app_dir/
compiler_v1 --version
```

支持命名选项：`--once`、`--jit_type`、`--aot_out`、`--mode`、`--debug`、`--log_level`、`--version`、`--help`、`--bc-out`、`--in`（可重复）、`--out`、`--runtime-hdr`、`--glue-out`、`--exe`、`--deps`、`--symbols`、`--toolchain`、`--cc`、`--cxx`、`--workdir`、`--keep-work`、`--no-start-group`。

- **通过 AOT 产物（`compiler_v1` / `bin/compiler`）调用**：无 gflags 拦截，命名选项与位置参数均可使用。
- **通过种子 `flua` 直接解释/JIT 运行 `selfhost/src`**：宿主会加载 `selfhost/src` 目录下的全部 `.lua` 文件。请使用位置参数（`flua --once selfhost/src in.lua out.c ...`），避免宿主 gflags 拦截未知 `--xxx` 选项。

### 实现约束

- **核心子集自包含**：`selfhost/src/` 下各模块仅使用 FakeLua 语言子集与核心原生模块（`string`/`table`/基础函数），不依赖任何可选外部模块。
- **运行时头内嵌**：`src/compile/c_runtime_cov.h` 经 `gen_embedded_runtime.lua` 以 16KB/块分块嵌入 `selfhost/src/embedded_runtime.lua`（避开 arena 单块上限），`c_escape` 与种子 `EscapeCStringLiteral` 逐字节一致；缺省使用内嵌副本，显式传入 `--runtime-hdr` 或第 4 位置参数时以文件为准。
- **入口参数传递**：AOT 胶水（`cmd/main.cpp` 的 `BuildAotGlueMain` 与 `selfhost/src/driver.lua` 的 `driver.glue_main` 按单元列表生成并保持同步）通过宿主 `State::SetProgramArgs` 注入 `os.argc()` / `os.argv(i)`。
