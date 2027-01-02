# fakecc_port

`fakecc_port/` is a port of FakeLua written in the [FakeCC](https://github.com/esrrhs/fakecc)-compatible `.cpp` dialect. Built with FakeCC for Linux x86_64, it produces the `flua` command-line host and the `libfakelua_cc.a` static library for C embedding.

## Overview & Architecture

FakeCC compiles a `.cpp` dialect with no preprocessor and no `#include`. Each source file is declared as `package main;`, and `src/sys_libc.cpp` declares the glibc/POSIX functions directly. `build.sh` combines the library sources into a single translation unit.

The compilation pipeline lexes Lua (`src/lexer.cpp`), parses it (`src/parser.cpp`, `src/ast.cpp`), and executes chunks through either the GCC JIT backend (`src/c_gen.cpp`, `src/gcc_jit.cpp`, `--jit_type=1`) or the register bytecode interpreter backend (`src/interpreter.cpp`, `--jit_type=2`). `src/state.cpp` implements the shared runtime state, arena allocation, tables, and error handling.

### Shared C Runtime

At build time, `build.sh` embeds the following files directly from the repository, which remain the single source of truth for both FakeLua implementations:

- [`src/compile/runtime/std_hosted.h`](../src/compile/runtime/std_hosted.h)
- [`src/compile/runtime/frame_track.h`](../src/compile/runtime/frame_track.h)
- [`src/compile/runtime/str_c.h`](../src/compile/runtime/str_c.h)
- [`src/compile/c_runtime_cov.h`](../src/compile/c_runtime_cov.h)

These are written to `build/embedded_runtime.cpp` and included in generated C units. `src/runtime_abi.cpp` defines a matching binary ABI so generated code and the host share 16-byte `CVar` values. The port applies a generation-time adjustment that retains deleted hash keys as tombstones, keeping `next()` and `pairs()` traversal valid after deletion. Edit the original runtime headers rather than the generated files.

### Execution Backends and Dynamic Loading

- **GCC JIT (`--jit_type=1`, default)**: `src/c_gen.cpp` and `src/gcc_jit.cpp` compile each generated C99 unit with `gcc -shared -fPIC -O2` into a shared library and load it with `dlopen`/`dlsym`. The `flua` executable is linked with `-rdynamic` so loaded scripts can resolve exported host runtime symbols; C hosts embedding the library must use the same linker option.
- **Register Bytecode Interpreter (`--jit_type=2`)**: `src/interpreter.cpp` compiles the Lua AST directly to flat register bytecode and executes it in-process without invoking GCC. It shares the same `FakeluaState`, 16-byte `CVar` ABI, full Lua 5.4 stdlib, and all 23 `libs/` modules.
- **Cross-backend closure isolation**: interpreter closures stay within the interpreter and GCC JIT closures stay within GCC JIT (cross-backend calls raise `"cross-backend closure call is not allowed"`); native C closures and `load()` source closures are callable from both backends.

Optional system libraries are loaded lazily through `dlopen`/`dlsym` when the corresponding extension needs them, and are not required to link the port:

| Module | System library |
|---|---|
| `compress` | liblz4, zlib, libzstd |
| `crypto` | libcrypto (OpenSSL) |
| `sqlite` | libsqlite3 |
| `mysql` | libmariadb or libmysqlclient |

## Feature Coverage

- **Core engine**: Lua 5.4 language features including integers and floats, binary-safe strings, tables and metatables, closures and upvalues, multiple returns and varargs, `<const>` and `<close>` attributes, loops, scoped `goto`, and error handling with `pcall`. An arena allocator manages runtime memory.
- **Lua 5.4 standard library**: basic library, `math`, `table`, `string` (patterns, formatting, packing, and `string.dump`), `utf8`, `io`, `os`, and `package` (including `require`, `load`, `loadfile`, and `dofile`).
- **Extension modules**: all 23 modules under `src/libs/`, registered automatically as global tables:
  - Data formats and serialization: `json`, `csv`, `ini`, `toml`, `url`, `xml`, `yaml`, `serialize`, `protobuf`
  - Utilities: `log`, `random`, `event`, `timer`, `runtime`, `container`, `process`
  - Compression and cryptography: `compress`, `crypto`
  - Networking and databases: `net`, `http`, `redis`, `sqlite`, `mysql` (`mysql` and `mysql_pool`)

### CLI, Multi-file Packages, and AOT

`fakecc_port/build/flua` accepts one or more scripts or directories. For a directory, it loads the non-hidden `.lua` files directly inside that directory in sorted order. Files can declare named modules with `package("Name")` and call functions across packages. A `package "main"` script runs its `init()` function, then repeatedly calls `update()` if present until `update()` returns a nonzero integer, and finally calls `fini()`.

| Option | Description |
|---|---|
| `-e <code>` | Execute inline Lua code |
| `--once` | Run the `init()` and `fini()` lifecycle once, skipping `update()` |
| `--aot_out=<exe>` | Compile scripts ahead of time into a standalone executable |
| `--dump-c` | Print generated C99 code and exit |
| `--jit_type=n` | Select execution backend: `1` = GCC JIT (default), `2` = Interpreter (matches C++ `flua`) |
| `-v`, `--version` | Print the version |
| `-h`, `--help` | Print usage |

`--aot_out` combines one or more scripts into a native executable linked against `libfakelua_cc.a`. The library path defaults to the location recorded at build time and can be overridden with the `FLUA_LIB_PATH` environment variable.

### C Embedding API

[`include/fakelua_cc.h`](include/fakelua_cc.h) defines the C API of `libfakelua_cc.a` and can also be included from C++. It provides state creation and destruction, backend selection (`flcc_set_jit_type` / `flcc_get_jit_type` with `FLCC_JIT_GCC = 1` and `FLCC_JIT_INTERP = 2`), compilation of strings and files, AOT compilation, chunk execution, calls into Lua functions, registration of native C functions and globals, value conversion, and error reporting.

## FakeCC Requirements

Building requires [FakeCC](https://github.com/esrrhs/fakecc) with `-rdynamic` support and all code generation and `-O2` fixes from the following pull requests:

- [esrrhs/fakecc#152](https://github.com/esrrhs/fakecc/pull/152): `-rdynamic` / `--export-dynamic` support for ELF executables
- [esrrhs/fakecc#153](https://github.com/esrrhs/fakecc/pull/153): preserve callee-saved registers for secondary return values
- [esrrhs/fakecc#154](https://github.com/esrrhs/fakecc/pull/154): forward aggregate call return values safely
- [esrrhs/fakecc#155](https://github.com/esrrhs/fakecc/pull/155): do not bypass blocks whose values are used later
- [esrrhs/fakecc#156](https://github.com/esrrhs/fakecc/pull/156): do not eliminate repeated pure calls that return multi-part aggregates

The build also needs Bash, Python 3, and `ar` (binutils). Running scripts through the JIT and producing AOT executables requires GCC.

## Build & Usage

Run the following commands from the repository root.

```bash
FAKECC=/path/to/fakecc OPT_LEVEL=-O2 bash fakecc_port/build.sh
```

`OPT_LEVEL` defaults to `-O2`. When `FAKECC` is set, the build uses that compiler. Otherwise it selects the first available compiler in this order:

1. `/workspace/github/fakecc/.worktrees/fix-o2-iotype-miscompile/build/fakecc`, if executable
2. `fakecc` on `PATH` (`command -v fakecc`)
3. `/workspace/github/fakecc/build/fakecc` as the final fallback

Outputs are `fakecc_port/build/flua` and `fakecc_port/build/libfakelua_cc.a`.

### Run Scripts

```bash
fakecc_port/build/flua -e 'print("hello", 1 + 2)'
fakecc_port/build/flua --jit_type=2 -e 'print("interp", 1 + 2)'
fakecc_port/build/flua script.lua --once
fakecc_port/build/flua library.lua main.lua --once
fakecc_port/build/flua scripts/ --once
fakecc_port/build/flua script.lua --dump-c

fakecc_port/build/flua scripts/ --aot_out=/tmp/my_script
/tmp/my_script
```

For example, two files in `scripts/` can share functions through named packages:

```lua
-- scripts/a_math.lua
package("MyMath")
function add(x, y)
    return x + y
end
```

```lua
-- scripts/b_main.lua
package "main"
function init()
    print(MyMath.add(2, 3))
    return 0
end
function fini() end
```

### Embed `libfakelua_cc.a`

```bash
gcc -O2 -rdynamic -Ifakecc_port/include fakecc_port/test/test_embed.c \
    fakecc_port/build/libfakelua_cc.a -lm -ldl -lpthread -o /tmp/fakelua_embed
/tmp/fakelua_embed
```

See [`test/test_embed.c`](test/test_embed.c) for a complete host. A host creates a state with `flcc_new_state()`, registers native functions with `flcc_register_cfunc()`, compiles and runs code with `flcc_compile_string()` or `flcc_compile_file()` followed by `flcc_run_chunk()`, calls Lua functions with `flcc_call_global()`, and releases the state with `flcc_close_state()`.

## Verification

The parity suites compare the port against the original C++ FakeLua implementation for both GCC JIT (`--jit_type=1`) and the Interpreter (`--jit_type=2`). They expect the reference binary at `build/bin/flua` (see the [main README](../README.md#quick-start)); phases 1–3 accept `JIT_TYPE=1|2` and `CPP_FLUA`, and phase 4 accepts `--jit-type 1|2`.

```bash
# GCC JIT parity (--jit_type=1)
JIT_TYPE=1 bash fakecc_port/test/run_phase1_parity.sh
JIT_TYPE=1 bash fakecc_port/test/run_phase2_parity.sh
JIT_TYPE=1 bash fakecc_port/test/run_phase3_libs_parity.sh
python3 fakecc_port/test/run_phase4_corpus_parity.py --jit-type 1 --workers 4 --timeout 15

# Interpreter parity (--jit_type=2)
JIT_TYPE=2 bash fakecc_port/test/run_phase1_parity.sh
JIT_TYPE=2 bash fakecc_port/test/run_phase2_parity.sh
JIT_TYPE=2 bash fakecc_port/test/run_phase3_libs_parity.sh
python3 fakecc_port/test/run_phase4_corpus_parity.py --jit-type 2 --workers 4 --timeout 15
```

| Suite | Coverage | GCC JIT (`-O2`) | Interpreter (`-O2`) |
|---|---|---|---|
| [`run_phase1_parity.sh`](test/run_phase1_parity.sh) | Core language, arithmetic, strings, tables, algorithms, closures, varargs, and errors. Rebuilds the port first. | 13/13 PASS | 13/13 PASS |
| [`run_phase2_parity.sh`](test/run_phase2_parity.sh) | Standard library, loading, multi-file packages, AOT, and the C embedding API (incl. cross-backend closure isolation). Builds only if outputs are missing. | 13/13 PASS | 13/13 PASS |
| [`run_phase3_libs_parity.sh`](test/run_phase3_libs_parity.sh) | All 23 extension modules. Uses the existing build. | 20/20 PASS | 20/20 PASS |
| [`run_phase4_corpus_parity.py`](test/run_phase4_corpus_parity.py) | Every script in `test/lua/`, run on a temporary copy. Uses the existing build. | 995/995 PASS (100.0%), 0 FAIL, 449 SKIP | 995/995 PASS (100.0%), 0 FAIL, 449 SKIP |

Phase 4 skips scripts that depend on C++ test hosts, parser-only fixtures, non-standalone package modules, or external environments. Use `--filter <substring>` to run a subset, `--workers` and `--timeout` to control concurrency and the per-script time limit, and `--show-failures` to control failure reporting.
