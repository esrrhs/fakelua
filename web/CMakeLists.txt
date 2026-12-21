# FakeLua browser runner: web_main.cpp -> fakelua_web.html/.js/.wasm
#
# Configure from the repository root with the Emscripten toolchain:
#   emcmake cmake -S . -B build-web -DFAKELUA_BUILD_WEB=ON \
#       -DFAKELUA_BUILD_TESTS=OFF -DFAKELUA_BUILD_BENCHMARKS=OFF
#   cmake --build build-web --target fakelua_web -j4
#
# Serve over http:// (file:// blocks streaming/instantiation of .wasm):
#   python3 -m http.server 8124 -d build-web/web

add_executable(fakelua_web web_main.cpp)
target_link_libraries(fakelua_web PRIVATE fakelua)

# web_main.cpp reaches into internal headers (var/var.h) for value
# formatting, mirroring what src/native/basic does for the built-in print.
target_include_directories(fakelua_web PRIVATE
    "${CMAKE_SOURCE_DIR}/src"
    "${CMAKE_SOURCE_DIR}/src/platform"
    "${CMAKE_SOURCE_DIR}/include")

set_target_properties(fakelua_web PROPERTIES SUFFIX ".html")
set_target_properties(fakelua_web PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/web")
# CMake does not infer --shell-file as a link dependency, so edits to the
# page shell would otherwise not trigger re-link/re-pack of the .html.
set_target_properties(fakelua_web PROPERTIES
    LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shell.html")

target_compile_options(fakelua_web PRIVATE
    "-fwasm-exceptions"
    "$<$<CONFIG:Release>:-O2;-g0>"
    "$<$<CONFIG:Debug>:-O0;-g>")

# Host-side ABI symbols the browser-compiled guest C may call. This mirrors
# the tcc_add_symbol table in src/jit/tcc_handle.cpp. They must be exported as
# wasm functions so the JS JIT bridge can inject them as guest imports.
set(FAKELUA_WEB_EXPORTED_FUNCTIONS
    "_main"
    "_malloc"
    "_free"
    "_flweb_eval"
    "_flweb_reset"
    "_flweb_generate_c"
    "_flweb_generate_bytecode"
    "_flweb_attach_jit"
    "_flweb_call_jit_i64"
    "_FakeluaAlloc"
    "_FakeluaThrowError"
    "_FakeluaThrowSpec"
    "_FakeluaCallByName"
    "_FakeluaCallByNameCached"
    "_FakeluaCallNativeCached"
    "_FlEvalLoadClosure"
    "_FakeluaInterpCall"
    "_FakeluaAllocMultiCVar"
    "_FakeluaSetMultiCVarElement"
    "_FakeluaJitContextPush"
    "_FakeluaJitContextPop"
    "_FakeluaLogLua"
    "_GetLogLevel"
    "_FlEnsureNativeSpecSnapshot"
    "_FakeluaRegisterLuaLoc"
    "_FakeluaRegisterFnMap"
    "_FakeluaPromoteConstBoxValue"
    "_FlHostStringLower"
    "_FlHostStringUpper"
    "_FlHostStringReverse"
    # libc entry points the generated C TU may lower directly to (e.g. the C
    # emitter turns math.random into rand/srand and formatting/scan helpers
    # call snprintf/memchr). The host is an Emscripten/musl image, so export
    # its implementations instead of re-implementing varargs in JS.
    "_snprintf"
    "_memchr"
    "_rand"
    "_srand")
list(JOIN FAKELUA_WEB_EXPORTED_FUNCTIONS "," FAKELUA_WEB_EXPORTED_FUNCTIONS_ARG)

target_link_options(fakelua_web PRIVATE
    "-fwasm-exceptions"
    "-sALLOW_MEMORY_GROWTH=1"
    "-sSTACK_SIZE=1048576"
    # Guest wasm images share the host memory/table and append their
    # functions to the indirect table.
    "-sALLOW_TABLE_GROWTH=1"
    "-sEXPORTED_FUNCTIONS=${FAKELUA_WEB_EXPORTED_FUNCTIONS_ARG}"
    # The page calls flweb_eval/flweb_reset through ccall; the JIT bridge
    # reaches the shared memory/table through wasmMemory/wasmTable.
    "-sEXPORTED_RUNTIME_METHODS=ccall,wasmMemory,wasmTable"
    # html-minifier-terser's JS pass mis-parses the inline runner script when
    # the demo <textarea> contains Lua comparisons like `n < 2`; the HTML is
    # tiny anyway, so skip post-link minification (the wasm is optimized and
    # stripped independently by -O2/-g0 above).
    "-sMINIFY_HTML=0"
    "--shell-file=${CMAKE_CURRENT_SOURCE_DIR}/shell.html"
    "$<$<CONFIG:Debug>:-g>"
    "$<$<CONFIG:Release>:-O2;-g0>")
