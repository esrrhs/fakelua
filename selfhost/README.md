# FakeLua Self-Hosted Compiler

[<img src="https://img.shields.io/github/actions/workflow/status/esrrhs/fakelua/selfhost.yml?branch=master&label=Selfhost">](https://github.com/esrrhs/fakelua/actions/workflows/selfhost.yml)
[<img src="https://img.shields.io/badge/self--hosted-Lua%20compiler-blue">](README.md)

[中文](README.zh.md) | English

A standalone compiler frontend and compilation driver implemented in FakeLua's own Lua subset, organized as `package` modules under `selfhost/src/`. Compiled via AOT into a standalone single-binary executable, it accepts a single `.lua` file, several files, or a directory, and can rebuild itself in an isolated clean-room environment without the repository build tree and reach a byte-identical multi-generation fixed point.

## Architecture & Boundary

- **Pure-Lua compiler frontend & driver (`selfhost/src/`)**:
  - Split by responsibility into `package` modules: `lexer` (tokenization), `parser` (string escape decoding and AST), `semantic` (scope, `<const>`, `goto`/label, kernel mode, constant folding, limit checks), `type_infer` (type inference and specialization analysis), `spec_emit` (table struct specialization emission), `codegen` (C code generation), `embedded_runtime` (embedded `c_runtime_cov.h`), `driver` (CLI parsing, input collection, glue template, GCC/TCC linking, `FLSDK001` SDK handling), and `main` (compile entry points and `init`/`update`/`fini`). Cross-module calls use `package "Name"` declarations and `Name.fn(...)` calls.
  - Implements lexing, parsing, and semantic validation (`<const>`, `goto`/labels, `--mode=kernel`, file-level constant evaluation, parameter/register limit simulation, `_VERSION` and `math`/`string`/`utf8` static constant folding, host symbol pruning, etc.).
  - Implements type inference and optimized C code generation: per-function numeric specialization clones and dispatch, table struct specialization (`flua_spec_*`), expression-level guarded fast paths for numeric operations and table access, `math`/`string` native call inlining, streaming C output, and embedded runtime headers (no external header file required by default).
  - Includes a pure-Lua compilation driver that reads source files, emits C and glue code, and invokes GCC or the built-in TCC toolchain to compile and link standalone executables.
- **Multi-file / directory AOT (seed `flua` and self-hosted compiler)**:
  - `flua --aot_out=<exe>` accepts one `.lua` file, several `.lua` files, or directories (each directory contributes its `.lua` files in sorted order). The self-hosted compiler accepts a single `<in.lua>`, a directory `<in-dir>`, or repeated `--in` options (files or directories).
  - A single input keeps the unprefixed AOT exports. With several translation units, each unit exports `<prefix>__fakelua_bind`, `<prefix>__fakelua_aot_manifest`, and `<prefix>__fakelua_aot_manifest_count` with a per-unit prefix (`u0_`, `u1_`, ...), and its generated functions are emitted as `static`, so units that define same-named functions link together without symbol clashes.
  - The generated glue binds every unit and registers every unit's manifest before running any unit's `__fakelua_init`, so cross-`package` calls see all registered functions; it then runs the `main.init` / `main.update` / `main.fini` lifecycle.
  - For several inputs, the self-hosted compiler writes one `.c` per unit into the output directory; `link-program` and `build-program` accept either a single `.c` or such a directory.
- **C++ bootstrap seed (`flua`)**:
  - The C++ `flua` built from `src/compile/` serves as the bootstrap seed and default host frontend, producing the initial AOT `compiler_v1` binary and acting as the differential-testing reference.
- **C++ core runtime & external plugins**:
  - `libfakelua.a` (`state`/`var`/`interp`/`jit` and core standard libraries) is the shared host runtime linked by the seed `flua`, the self-hosted compiler (`v1`/`v2`), and AOT-compiled user programs.
  - Optional third-party modules (Boost, libevent, OpenSSL, etc.) are packaged as external dynamic library plugins (`lib/libfakelua_*.so`) loaded on demand via `dlopen`, keeping the core single executable lean.
- **Single executable & embedded SDK**:
  - The seed `flua` and self-hosted `compiler_v1`/`compiler_v2` are standalone single executables carrying an embedded core SDK payload (`FLSDK001`, containing core `.a` archives, headers, and the dependency manifest).
  - When `--deps` is not specified, the driver extracts the embedded SDK from its own executable to compile and link; every linked next-generation executable automatically inherits the same SDK payload.

## Verification & CI

### Unit Tests (`test/test_selfhost.cpp`)

| Test Case | Coverage |
|------|------|
| `selfhost_lexer.tokenize_matches_flexer_on_corpus` | Token-by-token lexer differential testing (kind, text, line/col span, error phrases) across the entire `test/lua` corpus |
| `selfhost_parity.corpus_matches_seed_frontend` | Accept/reject decision and error-category parity against the seed frontend across `test/lua` |
| `selfhost_parity.corpus_runtime_seed_vs_selfhost` | Zero-exclusion runtime differential testing across all 1,084 files in `test/lua` |
| `selfhost_spec.math_param_clones_emit_and_run` | Codegen and runtime verification for per-function numeric specialization clones |
| `selfhost_spec.table_struct_spec_emit_and_run` | Codegen and runtime verification for table struct specialization (`flua_spec_*`) |
| `selfhost_compiler.byte_identical_fixed_point` | Multi-generation fixed-point check (`v1 -> v2`) of the multi-file `selfhost/src/` compiler, asserting byte-identical per-unit C files and glue output |
| `selfhost_compiler.multifile_directory_aot_and_cross_package` | Multi-file / directory AOT with both seed `flua --aot_out` and the self-hosted compiler (directory input and repeated `--in`), checking cross-`package` calls and same-named functions in different units |

### Packaging, Clean-Room & CI

- **Packaging (`selfhost/package.sh <static-build-dir> <out-dir>`)**: Uses the seed `flua` from a static build (`-DFAKELUA_BUILD_SHARED=OFF`) to AOT-build `bin/compiler_v1` and assemble a relocatable self-hosting distribution directory.
- **Clean-room check (`selfhost/clean_room_check.sh <package-dir> [work-dir]`)**: Copies the package into an isolated directory and verifies:
  - A standalone `compiler_v1` placed in an empty directory (without `lib/`) compiles itself and links `compiler_v2` using its embedded SDK;
  - `v1 -> v2 -> v3` generate byte-identical C and glue files;
  - Embedded runtime header and external header file paths produce byte-identical output;
  - Sample programs built by the packaged compiler run with expected output and exit codes, and the dependency manifest contains no absolute `LIBRARY` paths.
- **End-to-end check (`selfhost/e2e_check.sh <static-build-dir> [work-dir]`)**: Runs `package.sh` followed by `clean_room_check.sh` (wired to CTest `selfhost_package_cleanroom` on static non-Windows builds).
- **CI workflow (`.github/workflows/selfhost.yml`)**: Builds the static seed `flua` → runs `selfhost/e2e_check.sh` → packages and uploads `fakelua-selfhost-dist.tar.gz`.

## Package Layout

```text
<dist>/
├── bin/
│   ├── flua              # Seed single executable (embedded core SDK: FLSDK001)
│   ├── compiler_v1       # Self-hosted compiler single executable (embedded core SDK)
│   ├── compiler          # Wrapper script (sets FAKELUA_MODULE_PATH and forwards CLI args)
│   ├── build-program     # Convenience script: Lua file or directory -> standalone executable
│   └── link-program      # Link helper: prog.c (or directory of unit .c files) + glue.cpp -> executable
├── include/              # c_runtime_cov.h, fakelua.h
├── src/                  # Header tree required for compiling glue code
├── generated/            # Build-time generated headers (if present)
├── third_party/          # Core build-time headers such as libtcc.h / tinycc_include (if present)
├── lib/
│   ├── *.a               # Core static archives (libfakelua.a, libtcc.a, etc.)
│   └── libfakelua_*.so   # Optional external native module plugins (loaded via dlopen)
├── fakelua_aot_deps.txt  # Relocatable relative-path dependency manifest
├── selfhost/src/         # Source copies of the self-hosted compiler modules
└── SEED.txt              # Seed commit and artifact hash record
```

## CLI Usage & Constraints

### Invocation

```bash
# Positional arguments
compiler [options] <in.lua | in-dir> <out.c | out-dir> [glue-out] [runtime-hdr] [exe] [deps]

# Emit C and glue code only
compiler_v1 prog.lua prog.c prog_glue.cpp

# Compile and link directly to an executable using the embedded SDK (GCC / TCC)
compiler_v1 --in=prog.lua --out=prog.c --glue-out=prog_glue.cpp --exe=prog
compiler_v1 --toolchain=tcc --in=prog.lua --out=prog.c --glue-out=prog_glue.cpp --exe=prog

# Multi-file / directory input: one .c per unit is written into the output directory
compiler_v1 src_dir out_dir out_glue.cpp
compiler_v1 --in=a.lua --in=b.lua --out=out_dir --glue-out=out_glue.cpp --exe=prog

# Seed AOT: one file, several files, or a directory
flua --aot_out=prog src_dir
flua --aot_out=prog a.lua b.lua
```

Supported named options: `--in` (repeatable), `--out`, `--runtime-hdr`, `--glue-out`, `--exe`, `--deps`, `--mode`, `--version`, `--symbols`, `--toolchain`, `--cc`, `--cxx`, `--workdir`, `--keep-work`, `--no-start-group`.

- **Via AOT binary (`compiler_v1` / `bin/compiler`)**: No gflags interception; both named options and positional arguments are supported.
- **Via seed `flua` (`flua selfhost/src ...`)**: The host loads every `.lua` file in the `selfhost/src` directory. Use positional arguments (`flua --once selfhost/src in.lua out.c ...`) so host gflags does not intercept unknown `--xxx` flags.

### Implementation Constraints

- **Self-contained core subset**: The modules in `selfhost/src/` use only FakeLua's Lua subset and core native modules (`string`/`table`/basic functions) with no optional external dependencies, so they run directly under `FAKELUA_MINIMAL=ON` builds.
- **Embedded runtime header**: `src/compile/c_runtime_cov.h` is embedded in `selfhost/src/embedded_runtime.lua` in 16KB chunks via `gen_embedded_runtime.lua` (staying under the arena single-chunk limit), with `c_escape` byte-identical to the seed's `EscapeCStringLiteral`. The embedded copy is used by default; passing `--runtime-hdr` or the 4th positional argument overrides it with a file.
- **Program arguments**: AOT glue (generated per unit list by `BuildAotGlueMain` in `cmd/main.cpp` and by `driver.glue_main` in `selfhost/src/driver.lua`) injects `os.argc()` / `os.argv(i)` through `State::SetProgramArgs`.
