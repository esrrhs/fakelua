# FakeLua
[<img src="https://img.shields.io/github/license/esrrhs/fakelua">](https://github.com/esrrhs/fakelua)
[<img src="https://img.shields.io/github/languages/top/esrrhs/fakelua">](https://github.com/esrrhs/fakelua)
[<img src="https://img.shields.io/github/actions/workflow/status/esrrhs/fakelua/build.yml?branch=master&label=Linux">](https://github.com/esrrhs/fakelua/actions/workflows/build.yml)
[<img src="https://img.shields.io/github/actions/workflow/status/esrrhs/fakelua/build_with_macos.yml?branch=master&label=macOS">](https://github.com/esrrhs/fakelua/actions/workflows/build_with_macos.yml)
[<img src="https://img.shields.io/github/actions/workflow/status/esrrhs/fakelua/build_with_windows.yml?branch=master&label=Windows">](https://github.com/esrrhs/fakelua/actions/workflows/build_with_windows.yml)
[<img src="https://img.shields.io/github/actions/workflow/status/esrrhs/fakelua/build_with_wasm.yml?branch=master&label=WASM">](https://github.com/esrrhs/fakelua/actions/workflows/build_with_wasm.yml)
[<img src="https://img.shields.io/github/actions/workflow/status/esrrhs/fakelua/selfhost.yml?branch=master&label=Selfhost">](https://github.com/esrrhs/fakelua/actions/workflows/selfhost.yml)
[<img src="https://img.shields.io/github/actions/workflow/status/esrrhs/fakelua/cppcheck.yml?branch=master&label=CppCheck">](https://github.com/esrrhs/fakelua/actions/workflows/cppcheck.yml)
[<img src="https://img.shields.io/github/actions/workflow/status/esrrhs/fakelua/fuzz.yml?branch=master&label=Fuzz">](https://github.com/esrrhs/fakelua/actions/workflows/fuzz.yml)
[<img src="https://img.shields.io/badge/self--hosted-Lua%20compiler-blue">](selfhost/README.md)
[![codecov](https://codecov.io/gh/esrrhs/fakelua/graph/badge.svg?token=9ZCUH1Q632)](https://codecov.io/gh/esrrhs/fakelua)

[中文](README.zh.md) | English

FakeLua is an embeddable Lua-subset runtime and self-hosted compiler for high-performance hosts. Scripts are compiled to bytecode for the built-in interpreter (`JIT_INTERP`) or to C code that is turned into native code by the TCC or GCC JIT (`JIT_TCC` / `JIT_GCC`); in the browser, the same generated C is compiled to WebAssembly by an in-page `clang.wasm` toolchain (`JIT_WASM`). FakeLua ships a pure-Lua self-hosted compiler frontend (`selfhost/src/`) that produces standalone single-binary executables, a C++ native standard library (net/http/db/crypto/…) with optional modules loaded as external dynamic plugins, and an arena allocator with frame reset, so there is no GC pause.

## Design Philosophy & Memory Model

FakeLua was designed to address the **throughput jitter and memory bloat** caused by garbage collection in traditional scripting languages (standard Lua/LuaJIT) when used in **high-performance game servers** or similar real-time systems.

### 1. Scripting as High-Cohesion "Business Glue"
In a typical real-time high-performance server architecture:
*   **State & data reside in C++**: Core data structures (player state, world maps, monster attributes, physics engine) are all stored in efficient, compact, type-safe C++ on the host side.
*   **Stateless/shallow-state Lua logic layer**: Lua is used only for pure logic processing and business orchestration — reading C++ data and invoking C++ functions. Scripts should not retain large-scale data objects long-term.

### 2. Memory: Ultra-Fast Arena Pool + Frame Reset
To support this positioning, FakeLua **does not implement a complex dynamic garbage collector** (tri-color marking, generational GC, etc.). Instead, it uses an extremely efficient **Arena memory pool (Bump Allocator)**:
*   **Bump allocation ($O(1)$)**: When creating temporary variables (Table, String, Multi, etc.), FakeLua simply moves an offset pointer within a pre-allocated contiguous memory block. Allocation is nearly as fast as native stack allocation, without `malloc` fragmentation or overhead.
*   **Instant cleanup ($O(1)$)**: At the end of each frame or request processing, `State::Reset()` is called. It invokes destructors in reverse order, but instead of freeing individual blocks, the pool offset pointer is simply reset to zero. There is no complex object graph traversal, no system-level `free` cost or defragmentation — cleanup is instantaneous.

This design allows FakeLua to fully eliminate GC pause impact on frame rates while maintaining JIT native execution speed, keeping memory overhead at a completely predictable, extremely low level.

### 3. Engineering & Language Philosophy: Deliberate Trade-offs, Not Blind Cloning
FakeLua is not a blind clone of standard Lua's overly permissive dynamic features. Instead, it makes conscious, intentional trade-offs for **execution performance**, **large-scale engineering collaboration**, and **long-term maintainability**:

*   **Strict Function Arity Enforcement**:
    In standard Lua, calling a fixed-parameter function with too few arguments silently pads `nil`, and extra arguments are silently discarded. In large-scale, multi-developer projects, this looseness easily conceals bugs caused by signature changes, omitted arguments, or parameter mismatches. FakeLua deliberately tightens this rule:
    - Direct calls are strictly validated at **compile time**, rejecting mismatched argument counts with a compile error;
    - Dynamic / named calls are strictly intercepted at **runtime**, throwing an exception if argument count differs;
    - Functions legitimately expecting variable arguments must explicitly declare varargs (`...`). Strict arity keeps interfaces explicit, prevents silent runtime nil pollution, and enables the JIT compiler to emit direct, zero-overhead native C calls without redundant runtime nil padding or truncation boilerplate.
*   **No Implicit Globals**: Variables must be explicitly declared with `local`; undeclared assignments trigger compile errors, preventing accidental global pollution from typos.
*   **No Implicit Type Coercion**: Arithmetic operators do not implicitly convert strings to numbers (`"10" + 1` errors), keeping types predictable and enabling aggressive native numeric specialization.
*   **Static Native Dispatch**: Built-in C++ functions are statically dispatched by name at compile time rather than wrapped as first-class closure values, maximizing call performance.

## Core Features

- **Four execution backends**: `JIT_TCC`, `JIT_GCC`, `JIT_INTERP` and the browser `JIT_WASM`, selected per `Call` (see [Execution Backends](#execution-backends--runtime--distribution-forms)).
- **Several runtime and distribution forms**: an embeddable C++ library, the `flua` command-line host, standalone AOT executables, the self-hosted single-executable compiler, and the browser runner `fakelua_web.html` / `fakelua_web.js` / `fakelua_web.wasm`.
- **Type-driven specialization**: numeric parameter specialization and table struct specialization generate native C code on hot paths (see [Compilation Pipeline, Type Specialization & Compilation Cache](#compilation-pipeline-type-specialization--compilation-cache)).
- **GCC JIT filesystem cache**: compiled GCC shared libraries are cached on disk and reused across compilations.
- **No GC pause**: an arena (bump) allocator with frame reset gives predictable, low memory overhead.
- **Strict, analyzable dialect**: strict function arity, no implicit globals, no implicit string-to-number coercion.
- **Rich native standard library**: 30+ C++ modules; optional modules with third-party dependencies are external dynamic plugins by default.
- **Self-hosted compiler**: a pure-Lua compiler frontend and `flua` host, packaged as a single executable with an embedded SDK.

## Execution Backends & Runtime / Distribution Forms

### Execution Backends

The same `Call` API can target any registered backend (`enum JITType` in `include/fakelua.h`):

| Backend | Value | How it executes | Typical use |
|---|---|---|---|
| `JIT_TCC` | 0 | Embeds TinyCC and compiles the generated C in memory (fetched automatically by CMake) | Development, debugging, tests: very fast compilation |
| `JIT_GCC` | 1 | Invokes the system GCC (`-O3`; clang by default on macOS) to build a shared library, loaded and executed | Production: highest-quality native code |
| `JIT_INTERP` | 2 | Compiles to FakeLua bytecode and runs it on the built-in interpreter (`src/interp/`) | No host C compiler needed: portability, tooling, browser |
| `JIT_WASM` | 3 | Browser only: the generated C is compiled to a guest WebAssembly image by the page-side `clang.wasm` toolchain and attached to the runtime | Running scripts in the browser with JIT-compiled code |

```cpp
int ret = 0;
Call(s, JIT_GCC, "add", ret, 10, 20);    // Production: GCC (-O3)
Call(s, JIT_TCC, "add", ret, 10, 20);    // Dev/test: TCC (fast compile)
Call(s, JIT_INTERP, "add", ret, 10, 20); // Bytecode VM (no host C compiler)
```

`JIT_WASM` exists only in the browser build: the host process has no compiler that produces it, and host code iterates over host backends only.

### Runtime & Distribution Forms

| Form | Artifact | Backends | Notes |
|---|---|---|---|
| Embeddable library | `libfakelua` (shared by default, static with `-DFAKELUA_BUILD_SHARED=OFF`) | TCC / GCC / INTERP | Linked into a C++ host; see [C++ API Reference](#c-api-reference) |
| Command-line host | `flua` | TCC / GCC / INTERP | Runs scripts with the `init` / `update` / `fini` lifecycle |
| AOT executable | `flua --aot_out=<exe>` output | Native (GCC / TCC toolchain) | One or more scripts, or a directory, compiled to a standalone executable (requires a static build) |
| Self-hosted compiler | `compiler_v1` / `compiler_v2` single executable with embedded SDK (`FLSDK001`) | TCC / GCC / INTERP, plus AOT | See [Self-Hosted Compiler](#self-hosted-compiler) |
| Browser runner | `fakelua_web.html` + `fakelua_web.js` + `fakelua_web.wasm` | WASM (in-page `clang.wasm` JIT); INTERP via the exported `flweb_eval` | See [Web / WebAssembly Build](#web--webassembly-build) |

### WebAssembly Browser Runner

The browser runner is built with Emscripten. It compiles a Lua snippet to C inside the wasm module; the page then lazily loads the pinned `@live-codes/clang-wasm` toolchain (clang + wasm-ld, about 28 MB gz of assets, from `https://cdn.jsdelivr.net/` by default) in a Web Worker. clang/wasm-ld compile the generated C into a guest wasm image, which is instantiated against the same memory and indirect table as the engine and attached as `JIT_WASM` before it runs. The `print` output is captured on the page. The bytecode interpreter (`JIT_INTERP`) is also part of the wasm module and is reachable through the exported `flweb_eval` function, which the Node test suite uses.

- The native TCC/GCC backends are not compiled for Emscripten.
- External native module plugins are not supported on WebAssembly. The browser build enables only host-independent modules: JSON, CSV, INI, TOML, YAML and XML.
- The toolchain location can be overridden for self-hosting with `?clangBase=/clang/` and `?clangScript=/clang/toolchain.js`. Overrides accept only same-origin http(s) paths or `https://cdn.jsdelivr.net/`; other origins are rejected.
- "Reset state" destroys the Lua state and reclaims the guest JIT resources of earlier runs.
- The online playground at [https://esrrhs.github.io/fakelua/](https://esrrhs.github.io/fakelua/) serves this browser runner: pick a built-in example or type Lua code, view the interpreter bytecode listing and the generated C code, and run the code with the bytecode interpreter or the in-page `clang.wasm` JIT.

## Compilation Pipeline, Type Specialization & Compilation Cache

### Compilation Pipeline

```
Lua source
   ↓
[Lexing] → tokens (flexer)
   ↓
[Parsing] → AST (bison + syntax_tree)
   ↓
[File-level stmt check] → reject non-declaration statements (semantic_analysis)
   ↓
[Preprocessing] → normalized AST (preprocessor)
   ↓
[Semantic analysis] → analysis result (semantic_analysis)
   ↓
[Type inference] → type hints (type_inferencer)
   ↓
        ┌─────────────────────────────┬──────────────────────────────┐
        ↓                             ↓                              ↓
[C code generation]            [Bytecode codegen]            (shared AST)
   (c_gen)                        (interp/codegen)
        ↓                             ↓
[JIT TCC / GCC / WASM]         [Interpreter VM]
   native / guest wasm            (interp/interpreter)
        └───────────── Call(s, JIT_*, …) ─────────────┘
```

#### Numeric Specialization

The compiler automatically performs type inference and specialization for function math parameters:

1. [TypeInferencer](src/compile/type_inferencer.h) runs iterative fixed-point inference on each top-level function (leave-one-out) to identify parameters that truly participate in arithmetic (math params).
2. [CGen](src/compile/c_gen.h) generates $2^k$ specializations (`int64_t` / `double` combinations) plus a runtime entry dispatcher that routes to the appropriate specialization based on actual argument types.
3. Specialized bodies use native C types (`int64_t`/`double`) for arithmetic and generate native C `bool` for comparisons, completely eliminating boxing overhead on hot paths.

```lua
-- Example Lua function: recursive Fibonacci
function fib(n)
    if n <= 1 then return n end
    return fib(n - 1) + fib(n - 2)
end
```

Auto-generated specialized C code:

```c
// 1. Numeric specialization: params/return promoted to native int64_t, no boxing
static int64_t fib_spec_0(int64_t n) {
    if (n <= 1) {
        return n;
    }
    return fib_spec_0(n - 1) + fib_spec_0(n - 2);
}

// 2. Generic entry dispatcher: fast type check, zero-overhead routing
static CVar fib_dispatcher(CVar n_var) {
    if (LIKELY(n_var.type_ == VAR_INT)) {
        return (CVar){.type_ = VAR_INT, .data_.i = fib_spec_0(n_var.data_.i)};
    }
    // ... dynamic dispatch to double specialization or generic CVar path
}
```

With recursive Fibonacci (n=32) as an example, the GCC backend is **53.5x** faster than Lua 5.4 on the 2026-11-30 run, and the TCC backend is **1.3x** faster (see [benchmark/README.md](benchmark/README.md) / [中文](benchmark/README.zh.md)).

#### Table Struct Specialization

If a Table constructor can statically infer all its keys at compile time (string literals, explicit/implicit integer indices, booleans, floats), the compiler specializes it as a C struct:

1. **Struct layout generation**: The compiler dynamically generates a C struct layout at compile time, with each specialized key mapped to a fixed-offset member.
2. **Initialization & deduplication**: Constructor initialization fills the JIT specialized struct in a single pass (following Lua's left-to-right order) and checks for duplicate keys at compile time.
3. **Ultra-fast pointer-offset access**: For specialized key reads/writes, pointer offset macros (`FL_SPEC`/`FL_SET_SPEC`) are used directly, completely avoiding hash lookups and key comparisons.
4. **Dynamic fallback**: If the key used for read/write is a dynamic variable, it falls back to runtime dynamic dispatch via registered `spec_get` / `spec_set` function pointers.

```lua
-- Example Lua code: defining and accessing Table fields
local point = { x = 10, y = 20 }
point.x = point.x + 5
```

Auto-generated specialized C struct and pointer-offset access:

```c
// 1. Compile-time key layout inference, auto-generate C struct definition
typedef struct Table_Spec_1 {
    CVar x;
    CVar y;
} Table_Spec_1;

// 2. On Table initialization, bind specialized struct layout and spec accessors
SET_TABLE_SPEC(point, Table_Spec_1, spec_get_fn, spec_set_fn, 2);
FL_SET_SPEC(Table_Spec_1, point, x, 0, (CVar){.type_ = VAR_INT, .data_.i = 10});
FL_SET_SPEC(Table_Spec_1, point, y, 1, (CVar){.type_ = VAR_INT, .data_.i = 20});

// 3. Field access converted to ultra-fast pointer member offsets (no hash table lookup)
FL_SPEC(Table_Spec_1, point, x) = NativeAdd(FL_SPEC(Table_Spec_1, point, x), (CVar){.type_ = VAR_INT, .data_.i = 5});
```

### GCC JIT Filesystem Cache

GCC JIT caches compiled shared libraries by default. `StateConfig::gcc_config`
has `enable_cache` (default `true`) and `cache_directory`. An empty directory uses
`<system-temp>/fakelua/cache/uid-<uid>` on POSIX (typically
`/tmp/fakelua/cache/uid-1000` on Linux), or `<system-temp>/fakelua/cache` on Windows.
The system temp directory is selected by the same helper as transient JIT files,
including platform temp environment settings; macOS/Windows may use a per-user
temp directory rather than `/tmp`. An explicit `cache_directory` overrides this.
POSIX cache directories must belong to the current user and have mode 0700;
untrusted writable/foreign-owned parent directories are rejected. Cache failures
fall back to normal compilation.

The key includes the complete generated C (including Lua debug path), optimization
mode, compiler, relevant compiler environment, and a source/build ABI fingerprint.
System header and compiler/backend/assembler/linker/support-library contents are
validated before reuse. Custom GCC include/library configurations, compiler search-path environment
overrides, wrapper scripts and coverage builds bypass caching. TCC remains in-memory; INTERP is unchanged. Compiler wrappers
with hidden inputs must disable caching or use a separate cache directory when
those inputs change. Do not modify a toolchain concurrently with compilation.

`cache_max_entries` defaults to **256 complete entries per cache directory**.
Set it to `0` for unlimited entries, or set `enable_cache=false` to disable caching.
Lookup/publication trims excess entries in publication order (FIFO, not LRU): hits
do not refresh an entry's age. A directory-wide thread/process lock coordinates
restore, publication and eviction; actual C compilation stays outside that lock.
Use the same limit for clients sharing a directory; each operation applies its
client's configured limit. Deletion failures are best effort and can temporarily
leave the directory above the limit; a later operation tries again. This is an
entry-count limit, not a byte limit; partial/staging and unrelated files do not count.

Striped key thread/process locks and atomic directory publication prevent partial hits;
corrupt/stale entries are rebuilt. Every load gets a private image, then binds State,
heap slots and interned string IDs once to generated C statics. This preserves
cross-module string identity, independent globals/closures and allocation lifetimes;
the execution hot path performs no cache lookup. Hits skip C compilation/linking, not the Lua frontend; a cheap compiler-version
query still verifies the selected toolchain.

Cache directories contain executable code: keep them private and on a local
filesystem supporting advisory locks and atomic rename. System temp cleanup is
OS/admin-policy dependent, not guaranteed. Removing entries or the cache subtree
causes cache misses/recompilation, not loss of loaded modules (their images are
private copies outside the cache). If a cleaner unlinks a live POSIX lock inode,
advisory exclusion alone does not hold: detached locks are detected where possible,
writer-private staging, atomic publication and image validation keep cleanup races
best effort rather than a source of partial executable images. Redundant compilation
and temporary cap overshoot are possible during external cleanup. Lock metadata
is bounded to 256 key stripes plus one index lock; eviction never unlinks locks.
For deterministic manual cleanup, stop cache users before removing its directory.
Interrupted writers may leave writer-private `.tmp.*` directories; these do not count
toward the limit and can be removed with the cache when it is idle. Legacy-format
`.tmp` staging for a key is cleared on its next publication. See
[the release benchmark harness](tools/benchmark_jit_cache.cpp) for measurement commands.

Cache synchronization does not make a State itself safe for concurrent use.

## Language Features

### Supported

- **Closures & upvalue capture**: Static AST analysis automatically derives scope and cross-function capture relationships. Captured variables are heap-boxed (`CVar *`), shared across closures in the same scope.
- **Multi-return & varargs**: Functions can `return a, b`; C++ side receives via `std::tie(a, b, c)`. Vararg functions with `...` fully supported.
- **Anonymous & higher-order functions**: `function(args) body end` as values, arbitrary callee calls like `tbl[key]()` or `(fn)()`.
- **Colon method syntax**: `obj:method(args)` sugar with implicit `self` parameter.
- **Generic `for in` iterators**: Stateless iterators, closure generators, and `pairs`/`ipairs` with native C struct-optimized loops.
- **Per-iteration loop variable capture**: Loop variables re-boxed each iteration for independent closure binding.
- **Package modules**: `package "Name"` for namespace isolation, zero-`require` cross-module calls.
- **Complex global initialization**: Arbitrary expressions as file-level variable initializers, executed in generated `__fakelua_init()`.
- **NativeObject & C++ interop**: Host-side object mapping with group arena batch release, C++ member method binding via `RegisterMethod`, colon-syntax calls from Lua.
- **Lua 5.4 pattern matching**: `string.find`/`match`/`gmatch`/`gsub` use a self-contained Lua-pattern engine (`%d`/`%w` classes, custom sets, lazy `-`, captures, frontier `%f[set]`, balanced `%bxy`), fully compatible with standard Lua.
- **String algorithms**: `string.trim`/`trim_left`/`trim_right`/`split`/`join`/`replace`/`starts_with`/`ends_with`/`contains`/`iequals`/`icontains`/`istarts_with`/`iends_with` via Boost.Algorithm.

### Not Supported / Differences from Standard Lua

- **Strict function arity**: Fixed-parameter functions require exact argument-to-parameter count matching. Calling with too few or too many arguments triggers compile-time or runtime errors instead of silently padding nil or discarding extras (use `...` for variadic arguments).
- **Coroutines**: No `coroutine.create`/`resume`/`yield` support.
- **Metatables**: No `__index`, `__newindex`, metamethods, or operator overloading.
- **`require`/`module`**: No standard module system (replaced by `package "Name"` mechanism).
- **`rawequal`/`rawget`/`rawset`/`rawlen`**: Meaningless without metatables.
- **Debug library**: No `debug.*` standard library.
- **Implicit type coercion**: No string→number conversion in arithmetic (`"10" + 1` errors).
- **Implicit globals**: Local variables must be declared with `local`; implicit global declarations are rejected.
- **File-level locals are const bindings**: no whole-slot reassign after init; tables from `__fakelua_init` are deep-const; use NativeObject / `new_global_obj` for mutable cross-frame state.
- **File-level statements are declarations**: an optional package declaration (`package "Name"`, `package = "Name"`, or `package("Name")`) is the first statement when present. The other file-level forms are `local`, `local function`, and `function`. A top-level call, assignment, `return`, `if`, or `while` is a compile error (`unsupported file-level statement`). Omitting the package declaration is legal; `require` and `module` are not the module system. Cross-package calls are `pkg.func(...)`.
- **Only `nil` and `false` are false**: `0` is true, and `not false` is true.
- **Operator precedence matches Lua 5.4**. `^` and `..` are right-associative; every other binary operator is left-associative. `//` binds with `*` `/` `%`, so `a + b % 7` is `a + (b % 7)` and `a * b + c // d` is `(a * b) + (c // d)`.

  | precedence | operators |
  |---|---|
  | 1 | `or` |
  | 2 | `and` |
  | 3 | `<` `>` `<=` `>=` `~=` `==` |
  | 4 | `\|` |
  | 5 | `~` |
  | 6 | `&` |
  | 7 | `<<` `>>` |
  | 8 | `..` |
  | 9 | `+` `-` |
  | 10 | `*` `/` `//` `%` |
  | 12 | `^` |

- **String escapes match Lua, not C**: `\ddd` is a decimal byte, at most three digits, so `\033` is byte 33. `\xHH` is exactly two hex digits. ESC is `\x1b` or `\027`.
- **Colon calls insert the receiver**: `obj:f(1)` passes the same two arguments as `obj.f(obj, 1)`. A direct call that does not supply every parameter is a compile error. A call resolved by name, including a cross-package `pkg.func(...)`, is rejected at runtime when the count differs. `function T:f(...)` method definitions are rejected (`Unsupported function name with method definition`).
- **`json.encode` rejects array holes**: integer keys mean array intent, so a table whose keys are positive integers but not contiguous from 1 (`t[1]="a"; t[3]="c"`, or even `{[1001]=...}`) is an error instead of an object with `"1"`/`"3"` keys — the wire shape must not change silently. Keep protocol arrays gap-free (use `""` or `{}` placeholders, not nil), and use string keys (or `container.map`) for id-keyed maps. `#t` still stops at the first nil, like standard Lua; `serialize.encode/decode` keeps non-contiguous keys.
- **Syntax diagnostics preserve their own source location**: filename, line and column remain attached to nested compilation errors; multiline strings and Lua newline forms are counted correctly, and unfinished short strings have a clear reason.
- **Runtime errors carry the Lua source location and call stack**: `attempt to perform arithmetic on non-numeric value at main.lua:4` on all backends, followed by `stack traceback:` (most recent call first, with file, line, and function name), including native errors raised as `FakeluaException`. Arbitrary C++ exceptions retain existing backend-specific propagation behavior. `stacktrace` remains the C++ stack. Interpreter tail calls reuse the current frame.

### Kernel profile

`CompileConfig::mode` selects the language profile. The default is `CompileMode::Default`. `flua --mode=kernel` sets `CompileMode::Kernel`.

In kernel mode the compiler rejects:

- floating-point literals, such as `3.14`, `1.0`, and `1e2`
- the `/` operator; integer division is written `//`

The diagnostics are `floating-point literal is forbidden in --mode=kernel` and `float division '/' is forbidden in --mode=kernel`. The same file still compiles `3.14` and `1 / 2` in the default profile. Float specialization and the `double` stored in `CVar` stay on that path. Kernel mode does not save XMM registers and does not turn the C backend into a bare-metal backend.

### Host `CVar` is not a kernel value

Every JIT translation unit embeds `src/compile/c_runtime_cov.h` (the string lives behind `src/compile/c_runtime_header.h`). That header is a host runtime: it starts with `#include <math.h>`, then a run of `FL_*` macros that depend on the host JIT and a frame-arena `State`. fakecc has no preprocessor and cannot compile this C++. Do not wire the header into a kernel.

The value layout is 16 bytes, the union contains `double`, and a compile-time assert locks the size:

```c
typedef struct CVar {
    int type_;
    int flag_;
    union {
        bool b;
        int64_t i;
        double f;
        VarString *s;
        VarTable *t;
        VarMulti *m;
        VarClosure *cl;
    } data_;
} CVar;
typedef char check_cvar_size[sizeof(CVar) == 16 ? 1 : -1];
```

Leave the size, the field order, and that assert in place. A kernel value is a different representation, defined by fakeos `flrt`: one register-width `u64` whose low 3 bits are a tag (`nil`, small int, full `i64`, bool, string, table, closure, multi-return), with no `double` in the union. The two representations stay separate.

## Quick Start

### Building (Linux / macOS / Windows)

#### System Requirements
- **C++23** compiler (GCC 11+ / Clang 16+ / MSVC 2022+)
- CMake 3.5+
- make or ninja

#### Linux / macOS

```bash
cmake -S . -B build
cmake --build build --parallel
```

> On macOS, first `brew install lua cmake` and add `-DCMAKE_PREFIX_PATH="$(brew --prefix)"` to the cmake command.

Build only core library and CLI tools (no tests/benchmarks):

```bash
cmake --build build --target fakelua flua --parallel
```

Dependencies come through CPM (`CPM_SOURCE_CACHE`, default `~/.cache/CPM`). Boost is a
superbuild whose libraries are git submodules, so a cache entry can hold the repository
but have empty submodule worktrees — configure then reports one missing `Boost::*` target
after another. Configure stops with the repair command when it detects this; it is:

```bash
cd ~/.cache/CPM/boost/<hash>
git submodule update --init --depth 1 --jobs 8
git submodule foreach --recursive 'if [ -e .git ]; then git checkout HEAD -- .; fi'
```

#### Windows (MSYS2 + MinGW)

```bash
cmake -S . -B build -G Ninja
cmake --build build --parallel
ctest --test-dir build -V
```

### Web / WebAssembly Build

Requires the Emscripten SDK (`emcc` / `emcmake`; CI uses emsdk 7.0.5):

```bash
emcmake cmake -S . -B build-web -DFAKELUA_BUILD_WEB=ON \
    -DFAKELUA_BUILD_TESTS=OFF -DFAKELUA_BUILD_BENCHMARKS=OFF \
    -DCMAKE_BUILD_TYPE=Release
cmake --build build-web --target fakelua_web --parallel
```

The outputs are `build-web/web/fakelua_web.html`, `fakelua_web.js` and `fakelua_web.wasm`. Serve them over `http://` (`file://` blocks loading the `.wasm` file):

```bash
python3 -m http.server 8124 -d build-web/web
# open http://localhost:8124/fakelua_web.html
```

Node tests for the browser runner live in [`web/tests/`](web/tests): a lifecycle smoke test, the `JIT_INTERP` compatibility matrix, and the `clang.wasm` guest JIT matrix (which also checks program output against the expected results).

```bash
cd web/tests
npm ci
FAKELUA_WEB_JS=$PWD/../../build-web/web/fakelua_web.js npm test
```

The Emscripten build forces a static library and disables tests, benchmarks and dynamic external modules.

### Testing & Benchmarks

```bash
cmake -S . -B build -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
cmake --build build --parallel
ctest --test-dir build -V
./build/bin/bench_mark
```

> Unit tests and benchmarks require the Lua development package (header `lua.h` and library files).
> - Linux: `sudo apt-get install liblua5.4-dev` or `liblua5.3-dev`
> - macOS: `brew install lua`
> - Windows MSYS2: `pacman -S mingw-w64-ucrt-x86_64-lua`

### CLI Tool `flua`

```bash
./build/bin/flua <script.lua | dir/> [--once] [--jit_type=<0|1|2>]
```

Entry points are fixed and always live in package `main` — there are no flags to rename
them, so every app looks the same:

```lua
package "main"

function init() ... end      -- called once at startup
function update() ... end    -- called every frame
function fini() ... end      -- called once before exit
```

- `<script.lua | dir/>`: a single script, or a directory whose `.lua` files are all compiled (sorted by name)
- `--once`: run `init` + `fini` only, without the `update` loop (one-shot script / self-check)
- `--jit_type`: `0`=TCC, `1`=GCC, `2`=INTERP (bytecode VM). Only the backend you pick gets
  compiled: an INTERP run skips the GCC pass (~0.6 s per file) instead of paying for code it
  will never execute.
- `--log_level`: minimum log level, `3`=Warn by default (`0`=Trace … `6`=Off). A long-running
  host does not want the per-file INFO compile lines drowning out real errors; pass
  `--log_level=2` to get them back.
- `--debug`: Enable debug mode (default `false`; when `true`, outputs generated C source / richer diagnostics)

`update` is called back-to-back; a script that wants a fixed cadence paces itself, e.g.
`os.sleep(1000)` at the end of `update` (`os.sleep` takes milliseconds).

Graceful shutdown (both run `fini` first): return a non-zero code from `update`, or call
`flua.set_exit(code)` from Lua. Note that `os.exit` still exits immediately and skips
`fini`. Signals are not handled by flua -- installing a handler for SIGINT / SIGTERM is
the application's own decision.

Each lifecycle phase is a separate top-level Call. That matters because fakelua has no GC:
its frame arena is only reset when a top-level Call starts (reentrant count back to zero),
so a `while true` loop inside a single Lua Call would make the arena grow without bound.
Keep `update` to one frame of work (pump IO/timers, dispatch requests).

### Installation & CMake Integration

#### Install to System

```bash
# Build
cmake -S . -B build
cmake --build build --parallel

# Install (default prefix: /usr/local)
sudo cmake --install build
# or: cd build && sudo make install
```

`flua` is installed as its own component (`cli`) and is marked `OPTIONAL`, so installing
after building only the library succeeds even when `flua` was not built:

```bash
cmake --build build --target fakelua --parallel
sudo cmake --install build            # installs the library, skips the missing flua
sudo cmake --install build --component cli   # or: only the CLI
```

#### Using FakeLua in Other CMake Projects

After installing to your system, other CMake projects can discover and link FakeLua using standard `find_package`:

```cmake
cmake_minimum_required(VERSION 3.20)
project(my_project CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Discover FakeLua package
find_package(fakelua REQUIRED)

add_executable(my_project main.cpp)

# Link against fakelua (automatically sets up include directories and link flags)
target_link_libraries(my_project PRIVATE fakelua::fakelua)
# Alternatively, the unqualified alias is also supported:
# target_link_libraries(my_project PRIVATE fakelua)
```

In your C++ code:

```cpp
#include "fakelua.h"
// or
#include <fakelua/fakelua.h>
```

FakeLua also installs `fakelua.pc` for `pkg-config` consumers.

## C++ API Reference

### Quick Usage

```cpp
FakeluaStateGuard guard;
State* s = guard.GetState();
CompileFile(s, "script.lua", CompileConfig{.debug_mode = false});

int sum = 0;
Call(s, JIT_GCC, "add", sum, 10, 20); // embed-call a Lua function
```

### State Management

```cpp
// Manual management (not recommended — easy to leak)
State* s = FakeluaNewState(StateConfig{});
// ... use s ...
FakeluaDeleteState(s);

// Or RAII style (recommended)
FakeluaStateGuard guard(StateConfig{});
State* s = guard.GetState();
// ... use s ...
// automatically freed
```

### API Overview

| Function | Description |
|------|------|
| `FakeluaNewState()` | Create FakeLua state |
| `FakeluaDeleteState()` | Free FakeLua state |
| `CompileFile()` | Compile a Lua file |
| `CompileString()` | Compile a Lua code string |
| `Call()` | Invoke a compiled function |
| `GetLastRecordedCCode()` | Get the most recently compiled C code |
| `SetVarInterfaceNewFunc()` | Set custom VarInterface factory |
| `SetDebugLogLevel(s, level)` | Set this State's log level (`LogLevel::Warn` … `LogLevel::Trace`; Lua: `log.set_level`) |

### Type Conversion

Host code should use the public helpers; the `inter::` converters are the interpreter and
JIT internals and hosts are not supposed to depend on them.

```cpp
// Inside a native callback: read arguments (missing/nil argument -> default value)
int64_t id = GetNativeIntArg(s, args, n, 0, 0);
std::string name = GetNativeStringArg(s, args, n, 1, "anon");
bool flag = GetNativeBoolArg(s, args, n, 2, false);
double ratio = GetNativeFloatArg(s, args, n, 3, 1.0);

// Return values
return NativeString(s, name);   // also NativeInt / NativeBool / NativeFloat / NativeNil
```

### Registering a Native Function

Two forms. The callback form takes the raw `CVar` array and declares its arity
(`arg_count` + `is_vararg`):

```cpp
RegisterNativeFunction(s, "greet", 1, false,
    [](State *s, CVar *args, int n) -> CVar {
        return NativeString(s, "hello " + GetNativeStringArg(s, args, n, 0));
    });
```

The typed form wraps a `std::function` whose first parameter is `State *`. The template
parameters are `<Ret, Args...>`, so the signature has to be spelled out inside
`std::function<>` — that is the only form that compiles:

```cpp
RegisterNativeFunction(s, "hp_of", false,
    std::function<int64_t(State *, int64_t)>([](State *, int64_t id) { return id * 2; }));
```

Writing it as `RegisterNativeFunction<std::string(State *, int64_t)>(...)` passes the whole
function type as `Ret`; the header catches that with a `static_assert` that reports the
mistake directly instead of a wall of "function cannot return function type" errors.

### Table ↔ Object Mapping

```cpp
class CustomVar : public VarInterface { /* ... */ };
SetVarInterfaceNewFunc(s, []() { return new CustomVar(); });
// Table-type arguments in Call automatically construct CustomVar instances
```

## Standard Library & External Dynamic Plugins

FakeLua provides 30+ independent C++ native modules under `src/native/` (registered automatically on each `State`), covering math, string, table, IO, networking, timers, events, random, containers, compression, cryptography, serialization, databases, protobuf, config formats, logging, and subprocesses.

> **Full API reference:** [src/native/README.md](src/native/README.md) / [中文](src/native/README.zh.md)

| Category | Modules |
|----------|---------|
| Core Lua | `basic`, `math`, `table`, `string`, `os`, `utf8`, `io`, `random` |
| Runtime / I/O | `runtime` (`runtime.tick()`), `net` (TCP/UDP), `http` (HTTP/1.1), `url`, `timer`, `event` |
| Data | `json`, `csv`, `serialize`, `protobuf`, `container` (Boost.Container deque/vector/list/map/set) |
| Config | `yaml`, `toml`, `xml`, `ini` |
| Database | `mysql` (async + pool), `redis` (async), `sqlite` (synchronous) |
| Crypto / compress | `compress` (LZ4/zlib/gzip/Zstd), `crypto` (OpenSSL digests/ciphers, UUID, CRC-32, xxHash) |
| Process | `process` (`process.run`; does not replace `os.execute`) |
| Logging | `log` (levels, tagged output, file rotation) |
| Object | `object` (NativeObject Lua-side API) |

**Pattern note:** `string.find`/`match`/`gmatch`/`gsub` use **Lua 5.4 patterns** (a self-contained byte-pattern engine in `src/native/string/lua_pattern.*`), not ECMAScript/POSIX regex. See [Lua Pattern Matching](#lua-pattern-matching) below.

### Lua Pattern Matching

`string.find`/`match`/`gmatch`/`gsub` follow PUC-Rio Lua 5.4 semantics exactly, including:

- **Escapes**: `%.` `%(` `%)` `%%` `%+` ... for punctuation; `.` matches any byte.
- **Classes**: `%a %c %d %g %l %p %s %u %w %x` and their uppercase complements; `%z` matches the zero byte.
- **Sets/ranges**: `[set]`, `[^set]`, `[a-z]`, classes inside sets (`[%d_]`), leading `]`/`-` as literals.
- **Quantifiers**: `* + - ?` — including Lua's lazy `-` (`a.-b`).
- **Anchors**: `^` at pattern start, `$` at pattern end.
- **Captures**: nested `(...)`, position captures `()`, back-references `%1`… in patterns and `%0`…`%9` + `%%` in `gsub` replacement strings.
- **Frontier** `%f[set]` and **balanced match** `%bxy`.
- **`gsub`**: string/function/table replacements; a function/table result of `nil`/`false` keeps the original match; `plain=true` on `find` bypasses the pattern engine.
- **Malformed patterns raise an error** (caught by `pcall`) instead of silently returning no match.

```lua
string.match("limit=15", "%d+")                 --> "15"
string.gsub("hello world", "(%w+) (%w+)", "%2 %1")  --> "world hello", 1
string.match("a(b(c)d)e", "%b()")              --> "(b(c)d)"
```

> Lua patterns are *not* regular expressions: there is no alternation (`a|b`), and the escape prefix is `%`, not `\`. Scripts written for ECMAScript-style regular expressions (e.g. `"\\d+"`, `$1` replacements) must use Lua form (`"%d+"`, `"%1"`).

### External Dynamic Plugin Modules

With the default `FAKELUA_DYNAMIC_EXTERNAL_MODULES=ON`, optional native modules that depend on third-party libraries (Boost, libevent, OpenSSL, MariaDB, …) are built as separate dynamic libraries `libfakelua_<module>.so` / `.dylib` / `.dll`, while the core `libfakelua`, `flua` and the self-hosted single executable contain only the core runtime. Each `State` loads the plugins on demand when it is created.

- **Search order**: `StateConfig::external_module_dirs`, then the `FAKELUA_MODULE_PATH` environment variable (separated by `:` on POSIX, `;` on Windows), then the executable's directory and its `lib/` and `../lib` subdirectories, then the system library search path.
- **Selection**: `StateConfig::external_modules` limits loading to the listed module names (empty = all enabled external modules). A missing or unloadable plugin is logged as a warning and skipped, unless `StateConfig::strict_external_modules` is `true`, in which case it raises an error.
- **Per-module switches**: `FAKELUA_WITH_NET`, `FAKELUA_WITH_HTTP`, `FAKELUA_WITH_JSON`, … enable or disable individual native modules.
- **Static linking**: `-DFAKELUA_DYNAMIC_EXTERNAL_MODULES=OFF` links the enabled modules into the library instead. Windows with a static core cannot host dynamic plugins and falls back to static linking.
- **WebAssembly**: dynamic native modules are not supported.

## Self-Hosted Compiler

FakeLua includes a complete pure-Lua self-hosted compiler and `flua` script host (`selfhost/src/`, split into 10 `package` modules for lexing, parsing, semantic analysis, type inference, specialization emission, C code generation, VM bytecode generation, the embedded runtime header, the CLI/build driver, and the entry point):

- **Full frontend & optimization parity**: Implements lexing, parsing, semantic validation (`<const>`, `goto`/labels, `--mode=kernel`, constant folding, parameter/register limit checks), type inference, per-function numeric specialization clones, table struct specialization (`flua_spec_*`), expression-level guarded fast paths, embedded runtime headers, streaming C code generation, and pure-Lua driver invocation for GCC or the built-in TCC toolchain.
- **Full `flua` host & backend parity**: The self-hosted executable supports both direct script/directory execution (`--once`, default `init`/`update`/`fini` lifecycle with `flua.set_exit`, `--jit_type=0` in-memory TCC JIT, `--jit_type=1` in-memory GCC JIT, `--jit_type=2` pure-Lua VM bytecode backend `bc_gen.lua`, `--mode=kernel`, `--debug`, `--log_level`, `--version`, and program-arg forwarding) and multi-file/directory AOT (`--aot_out=<exe>` plus compiler CLI flags) without falling back to the C++ compiler frontend.
- **Seed & shared runtime boundary**: The C++ frontend (`flua`) serves as the bootstrap seed and default host frontend. The seed `flua`, the self-hosted compiler (`v1`/`v2`), and AOT-compiled user binaries all link against the shared C++ core runtime (`libfakelua.a`), while optional third-party modules (Boost, libevent, OpenSSL, etc.) are loaded on demand as external `.so` plugins (`lib/libfakelua_*.so`).
- **Standalone single executable & clean-room bootstrap**: `flua`, `compiler_v1`, and `compiler_v2` are single executables with the core runtime archives and TCC/GCC compilation headers embedded (`FLSDK001`). They can run and rebuild themselves in an isolated clean-room environment without the repository build tree.
- **Full unit-test suite driven by the self-hosted compiler**: Setting the environment variable `FAKELUA_SELFHOST_COMPILER=<path/to/compiler_v2>` routes every `CompileFile` / `CompileString` call (except `skip_jit` parse-only requests) to a resident `--worker` process of the self-hosted single executable. TCC/GCC backends load the generated C, and the INTERP backend loads the `FLBC0001` bytecode; host-registered native functions and module roots are passed to the worker as a symbol table. There is no fallback to the C++ seed frontend.
- **Verification & CI**: Covered by 9 unit tests in `test/test_selfhost.cpp` (token-level lexer diff, frontend static parity, zero-exclusion runtime differential testing across all 1,084 files in `test/lua` for both the C/TCC backend and the pure-Lua bytecode/INTERP backend, numeric/table specialization emit-and-run tests, byte-identical multi-generation fixed-point verification of the multi-file compiler, multi-file/directory AOT with cross-`package` calls, and direct-run `--jit_type=0/1/2` / `--once` / lifecycle / `--aot_out` / `--mode=kernel` CLI tests) plus `selfhost/e2e_check.sh` / `selfhost/clean_room_check.sh` and the [`.github/workflows/selfhost.yml`](.github/workflows/selfhost.yml) CI pipeline. That pipeline also builds `unit_tests`, runs the `selfhost_*` tests, and runs the full `unit_tests` suite with `FAKELUA_SELFHOST_COMPILER` pointing at the clean-room `compiler_v2`.

See [selfhost/README.md](selfhost/README.md) for CLI options, packaging layout, and clean-room verification details.

## Performance Benchmarks

Comparing Lua 5.4, FakeLua TCC, FakeLua GCC across 11 algorithms (Release `-O3` mode):

| Algorithm (typical params) | Lua 5.4 | FakeLua TCC | FakeLua GCC |
|---|---|---|---|
| Fibonacci n=32 | 290.1 ms | 222.4 ms (**1.3x**) | 5.4 ms (**53.5x**) |
| Sum n=5000000 | 33.8 ms | 16.2 ms (**2.1x**) | 2.0 ms (**16.7x**) |
| Popcount n=100000 | 17.5 ms | 3.2 ms (**5.6x**) | 1.0 ms (**16.9x**) |
| BubbleSort n=200 | 1.5 ms | 1.5 ms (1.0x) | 159.7 μs (**9.6x**) |
| Sieve n=5000 | 334.1 μs | 467.2 μs (0.72x) | 62.9 μs (**5.3x**) |
| FloatPoly n=1000000 | 91.2 ms | 13.8 ms (**6.6x**) | 3.7 ms (**24.4x**, matches C++) |

> On this 2026-11-30 run TCC is only slightly ahead of Lua on Fibonacci and slower on Sieve. GCC still leads the numeric cases, and FloatPoly matches handwritten C++. Full data is in [benchmark/README.md](benchmark/README.md) / [中文](benchmark/README.zh.md).

## Architecture: Key Components

| Module | Responsibility |
|------|------|
| `lexer/parser` | Lua lexing and parsing |
| `syntax_tree` | AST representation and traversal |
| `preprocessor` | Lua syntax normalization (e.g., functiondef hoisting) |
| `semantic_analysis` | Semantic and control flow analysis |
| `type_inferencer` | Static type inference and specialization decisions |
| `c_gen` | C code generation and type-driven optimization |
| `interp/*` | Bytecode codegen, opcodes, and interpreter VM |
| `compile_common` | Common type inference and codegen utilities |
| `jit/*` | TCC/GCC backends, GCC JIT filesystem cache, plus `Vm` function registry |
| `native/*` | Built-in standard libraries (net, http, db, crypto, …) |
| `state` | FakeLua runtime state management |
| `var` | Dynamic value CVar and conversion utilities |
| `selfhost/*` | Pure-Lua self-hosted compiler modules (`selfhost/src/`), packaging, and clean-room bootstrap scripts |
| `web/*` | Emscripten browser runner (`web_main.cpp`, `shell.html`) and its Node tests (`web/tests/`) |

## FAQ

### Q: Why choose a Lua subset over full Lua?
A: Certain dynamic features of full Lua (e.g., metatables) are difficult to compile efficiently. The subset focuses on statically analyzable common patterns, achieving near-C performance through type inference and JIT compilation.

### Q: How to choose among TCC, GCC, INTERP, and WASM?
A: **GCC** is the primary production backend (`-O3`). **TCC** compiles extremely fast for development and CI. **INTERP** runs bytecode without a host C compiler — good for constrained environments, tooling, and validating script semantics; hot paths can still call JIT closures when mixed. **WASM** is the browser backend, where the page compiles the generated C with `clang.wasm`.

### Q: Can it be used in embedded or constrained environments?
A: Yes — use **JIT_INTERP** (no GCC/TCC required at runtime) or the small **TCC** backend. Native modules that need OpenSSL/MySQL/etc. are optional at the dependency level for your build.

### Q: How to debug generated C code?
A: Enable `CompileConfig::debug_mode` to inspect logs and C code; use `GetLastRecordedCCode()` to export C code for analysis.

### Q: Is multithreading supported?
A: Each `State` is currently thread-local; in multithreaded environments, create an independent `State` per thread.

## License

FakeLua is released under the [MIT License](LICENSE).
