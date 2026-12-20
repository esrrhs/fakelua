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

target_link_options(fakelua_web PRIVATE
    "-fwasm-exceptions"
    "-sALLOW_MEMORY_GROWTH=1"
    "-sSTACK_SIZE=1048576"
    # The page calls flweb_eval/flweb_reset through ccall.
    "-sEXPORTED_RUNTIME_METHODS=ccall"
    # html-minifier-terser's JS pass mis-parses the inline runner script when
    # the demo <textarea> contains Lua comparisons like `n < 2`; the HTML is
    # tiny anyway, so skip post-link minification (the wasm is optimized and
    # stripped independently by -O2/-g0 above).
    "-sMINIFY_HTML=0"
    "--shell-file=${CMAKE_CURRENT_SOURCE_DIR}/shell.html"
    "$<$<CONFIG:Debug>:-g>"
    "$<$<CONFIG:Release>:-O2;-g0>")
