cmake_minimum_required(VERSION 3.5 FATAL_ERROR)
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)

project(fakelua VERSION 2.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)

# add dependencies
include(cmake/CPM.cmake)

# place binaries and libraries according to GNU standards
include(GNUInstallDirs)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_LIBDIR})
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_LIBDIR})
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_BINDIR})

# RPATH configuration
set(CMAKE_MACOSX_RPATH ON)
set(CMAKE_INSTALL_RPATH "${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_LIBDIR}")
set(CMAKE_INSTALL_RPATH_USE_LINK_PATH TRUE)

set(ENV{FAKELUA_HOME} "${CMAKE_CURRENT_SOURCE_DIR}/")

# Debug keeps assertions (no NDEBUG) and -O0. Every other configuration,
# including an unset CMAKE_BUILD_TYPE, stays -O3 -DNDEBUG so local and CI
# release/asan builds do not change. Coverage also forces -O0.
set(FAKELUA_DEBUG_BUILD OFF)
if (CMAKE_BUILD_TYPE STREQUAL "Debug")
    set(FAKELUA_DEBUG_BUILD ON)
endif ()

set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -Wall -Wno-unused-local-typedefs -Wno-unused-function -g3 -ggdb3 -fPIC")
set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -Wall -g3 -ggdb3 -fPIC")
if (NOT FAKELUA_DEBUG_BUILD)
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -DNDEBUG")
    set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -DNDEBUG")
endif ()

option(USE_ASAN "use asan" OFF)
if (USE_ASAN)
    message("build with asan")
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -fsanitize=address -fno-omit-frame-pointer")
    set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -fsanitize=address -fno-omit-frame-pointer")
endif ()

option(USE_COV "use cov" OFF)
if (USE_COV)
    message("build with cov")
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -fprofile-arcs -ftest-coverage -fprofile-update=atomic")
endif ()

if (APPLE)
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -Wno-non-pod-varargs")
endif ()

if (FAKELUA_DEBUG_BUILD OR USE_COV)
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -O0")
    set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -O0")
else ()
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -O3")
    set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -O3")
endif ()

find_program(FAKELUA_PYTHON NAMES python3 python REQUIRED)
set(FAKELUA_RUNTIME_EMBED_INC "${CMAKE_BINARY_DIR}/generated/c_runtime_embed.inc")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/src/compile/c_runtime_cov.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/compile/runtime/std_hosted.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/compile/runtime/std_freestanding_lp64.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/compile/runtime/std_freestanding_llp64.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/compile/runtime/std_freestanding.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/compile/runtime/frame_track.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/compile/runtime/frame_eh.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/compile/runtime/str_tcc.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/compile/runtime/str_c.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/cmake/gen_c_runtime_embed.py")
execute_process(
        COMMAND "${FAKELUA_PYTHON}"
        "${CMAKE_CURRENT_SOURCE_DIR}/cmake/gen_c_runtime_embed.py"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/compile/c_runtime_cov.h"
        "${FAKELUA_RUNTIME_EMBED_INC}"
        COMMAND_ERROR_IS_FATAL ANY)
include_directories("${CMAKE_BINARY_DIR}/generated")

find_program(CCACHE_PROGRAM ccache)
if (CCACHE_PROGRAM)
    message("build with ccache")
    set(CMAKE_CXX_COMPILER_LAUNCHER "${CCACHE_PROGRAM}")
    set(CMAKE_C_COMPILER_LAUNCHER "${CCACHE_PROGRAM}")
endif ()

option(FAKELUA_BUILD_TESTS "Build unit tests" ON)
option(FAKELUA_BUILD_BENCHMARKS "Build benchmarks" ON)
option(FAKELUA_BUILD_SHARED "Build libfakelua as a shared library (OFF = static .a)" ON)
option(FAKELUA_ENABLE_LLVM "Enable in-process LLVM/Clang C JIT backend (default ON; Emscripten forces OFF)" ON)

# ── Emscripten / WebAssembly build ──────────────────────────────────────
# The browser target runs the bytecode interpreter (JIT_INTERP) only. The
# TCC/GCC JIT backends emit/load native machine code (.so/.dylib, dlopen,
# fork+exec), which is impossible inside the wasm sandbox, and every optional
# native module pulls host-only dependencies (OpenSSL/libevent/Boost/
# MariaDB/...). Force a static, interpreter-only core before any option()
# declaration so the cache defaults are overridden cleanly.
option(FAKELUA_BUILD_WEB "Build the Emscripten/WebAssembly browser runner" OFF)
if (EMSCRIPTEN)
    set(FAKELUA_BUILD_TESTS OFF CACHE BOOL "Build unit tests" FORCE)
    set(FAKELUA_BUILD_BENCHMARKS OFF CACHE BOOL "Build benchmarks" FORCE)
    set(FAKELUA_BUILD_SHARED OFF CACHE BOOL "Build libfakelua as a shared library (OFF = static .a)" FORCE)
    set(FAKELUA_DYNAMIC_EXTERNAL_MODULES OFF CACHE BOOL "外部原生模块动态库" FORCE)
    set(FAKELUA_ENABLE_LLVM OFF CACHE BOOL "Enable optional in-process LLVM/Clang C JIT backend" FORCE)
    # 仅解锁无宿主依赖的纯 C++/单文件数据格式模块（JSON/CSV/INI/TOML/YAML/XML）；
    # 网络/数据库/加密/压缩/进程等仍依赖 OpenSSL/libevent/Boost 进程库或宿主能力，保持关闭。
    # JSON 仍会引入 Boost 超级构建的 json/charconv/system 目标，但这些库本身可交叉到 wasm。
    foreach (_fl_web_mod IN ITEMS
            NET HTTP URL TIMER EVENT MYSQL REDIS CRYPTO COMPRESS SERIALIZE
            PROTOBUF CONTAINER SQLITE PROCESS LOG RANDOM)
        set(FAKELUA_WITH_${_fl_web_mod} OFF CACHE BOOL "native ${_fl_web_mod} 模块" FORCE)
    endforeach ()
endif ()

# 静态库被可执行文件链接时必须整包拉入：运行时 JIT 生成的 .so 会回调 libfakelua
# 内部符号（FL_* 宏展开的 State 方法），这些符号宿主未必直接引用，普通归档链接
# 会把对应目标文件丢弃，dlopen 时报 undefined symbol。共享库形态直接链即可。
function (fakelua_link_fakelua target)
    if (FAKELUA_BUILD_SHARED)
        target_link_libraries(${target} PRIVATE fakelua)
    elseif (CMAKE_VERSION VERSION_GREATER_EQUAL 3.24)
        target_link_libraries(${target} PRIVATE $<LINK_LIBRARY:WHOLE_ARCHIVE,fakelua>)
    elseif (APPLE)
        target_link_libraries(${target} PRIVATE "-Wl,-all_load" fakelua)
    else ()
        target_link_libraries(${target} PRIVATE "-Wl,--whole-archive" fakelua "-Wl,--no-whole-archive")
    endif ()
endfunction ()

add_subdirectory(src)
add_subdirectory(libs)
if (NOT EMSCRIPTEN)
    add_subdirectory(cmd)
endif ()

if (EMSCRIPTEN AND FAKELUA_BUILD_WEB)
    add_subdirectory(web)
endif ()

enable_testing()
if (FAKELUA_BUILD_TESTS)
    add_subdirectory(test)
endif ()
if (FAKELUA_BUILD_BENCHMARKS)
    add_subdirectory(benchmark)
endif ()

option(BUILD_FUZZ "Build fuzz targets (requires clang)" OFF)
if (BUILD_FUZZ)
    add_subdirectory(fuzz)
endif ()

# ── Installation & CMake Package Export ──
# The Emscripten build produces a browser bundle, not a host package.
if (NOT EMSCRIPTEN)
# 库、头文件与包文件都留在默认 component；flua 单独是 cli component 且标了 OPTIONAL
# （见 cmd/CMakeLists.txt），所以「只构建库」之后执行安装不会因为缺可执行文件而失败。
install(FILES include/fakelua.h
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)
install(FILES include/fakelua.h
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/fakelua
)

include(CMakePackageConfigHelpers)

write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/fakeluaConfigVersion.cmake"
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)

configure_package_config_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/fakeluaConfig.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/fakeluaConfig.cmake"
    INSTALL_DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/fakelua"
    PATH_VARS CMAKE_INSTALL_INCLUDEDIR CMAKE_INSTALL_LIBDIR
)

install(EXPORT fakeluaTargets
    FILE fakeluaTargets.cmake
    NAMESPACE fakelua::
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/fakelua"
)

install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/fakeluaConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/fakeluaConfigVersion.cmake"
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/fakelua"
)

# pkg-config support
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/fakelua.pc.in"
    "${CMAKE_CURRENT_BINARY_DIR}/fakelua.pc"
    @ONLY
)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/fakelua.pc"
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/pkgconfig"
)
endif ()

