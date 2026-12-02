# Changelog

## Unreleased

### Language

- `flua --mode=kernel` (`CompileConfig::mode = CompileMode::Kernel`) rejects floating-point literals and `/` at compile time. The default profile, float specialization, and the 16-byte `CVar` stay as they are.
- Short-string `\xHH` escapes follow Lua (exactly two hex digits). `\ddd` stays decimal, so `\033` is byte 33.

## 2.1.0

This release covers the work after v2.0.0. The public ABI stays at `SOVERSION` 2.

### Runtime and language

- Runtime errors on TCC, GCC, and the interpreter include the Lua source location and a Lua call stack.
- Syntax diagnostics keep their own file, line, and column, including multiline strings and unfinished short strings.
- Fixed-arity calls, assignment, comparison, `for` loops, and the numeric/string/table libraries follow the Lua 5.4 behavior FakeLua claims to support.
- File-level function bindings cannot be replaced after initialization. File-level locals stay const.
- `string.find` / `match` / `gmatch` / `gsub` use the Lua 5.4 pattern engine.
- Tables have a contiguous array part. `json.encode` rejects holes in an integer-key array.
- `flua` always enters through package `main` and calls `init`, `update`, and `fini`.

### Performance

- GCC JIT caches private shared-library images, publishes them atomically, and on POSIX opens a cache hit without copying it again.
- Hot generated code uses an inline call-site cache, an O(1) active source location, and safer captured-variable access.
- The interpreter keeps its runtime state on `State`, speeds up named calls and exact tail calls, and caches the resolved target of a named call site.
- Benchmark notes were remeasured on 2026-11-30. Named interpreter calls are much closer to Lua than the old 6–8x figures, and `string.gsub` is documented as a Lua 5.4 pattern.
- Creating an interpreter closure no longer allocates a heap vector for the common small upvalue count.

### Build, coverage, and CI

- `CMAKE_BUILD_TYPE=Debug` compiles with assertions enabled and `-O0`. Other configurations, including an unset build type, stay `-O3 -DNDEBUG`. The Linux `debug` CI job passes `Debug`.
- The AddressSanitizer CI job reports leaks at process exit.
- `src/compile/c_runtime_cov.h` is the only runtime body. CMake generates the embedded string used by the JIT and by coverage line mapping. Configure needs `python3`, and the Windows jobs install it.
- TinyCC is pinned to commit `0fb54300b56512754221d80adda85ddb9815bceb`.
- Fuzz targets compile and, for the differential target, execute the interpreter as well as GCC.
- The Windows ccache key no longer includes the commit SHA, so later commits on the same branch can reuse it.
