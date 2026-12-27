cmake_minimum_required(VERSION 3.5 FATAL_ERROR)

project(libfakelua)

include(ExternalProject)
include(GNUInstallDirs)
include(ProcessorCount)

# ── native 模块可选编译 ──
# 核心模块常开：basic/io/math/object/os/string/table/utf8（object 的注册入口在
# native_object.cpp 里，顺带注册这组核心库）。其余模块默认全开（保持既有行为），
# 可逐个用 -DFAKELUA_WITH_<X>=OFF 关掉。
option(FAKELUA_WITH_NET "native net 模块" ON)
option(FAKELUA_WITH_HTTP "native http 模块（依赖 net）" ON)
option(FAKELUA_WITH_URL "native url 模块" ON)
option(FAKELUA_WITH_TIMER "native timer 模块" ON)
option(FAKELUA_WITH_RUNTIME "native runtime（runtime.tick）模块" ON)
option(FAKELUA_WITH_EVENT "native event 模块" ON)
option(FAKELUA_WITH_MYSQL "native mysql 模块" ON)
option(FAKELUA_WITH_REDIS "native redis 模块" ON)
option(FAKELUA_WITH_CRYPTO "native crypto 模块" ON)
option(FAKELUA_WITH_COMPRESS "native compress 模块" ON)
option(FAKELUA_WITH_JSON "native json 模块" ON)
option(FAKELUA_WITH_SERIALIZE "native serialize 模块" ON)
option(FAKELUA_WITH_PROTOBUF "native protobuf 模块" ON)
option(FAKELUA_WITH_CONTAINER "native container 模块" ON)
option(FAKELUA_WITH_YAML "native yaml 模块" ON)
option(FAKELUA_WITH_XML "native xml 模块" ON)
option(FAKELUA_WITH_TOML "native toml 模块" ON)
option(FAKELUA_WITH_INI "native ini 模块" ON)
option(FAKELUA_WITH_CSV "native csv 模块" ON)
option(FAKELUA_WITH_SQLITE "native sqlite 模块" ON)
option(FAKELUA_WITH_PROCESS "native process 模块" ON)
option(FAKELUA_WITH_LOG "native log 模块" ON)
option(FAKELUA_WITH_RANDOM "native random 模块" ON)

# http 的实现直接用 net 的 net_common，关 net 时强制连带打开。
if (FAKELUA_WITH_HTTP AND NOT FAKELUA_WITH_NET)
    message(STATUS "FAKELUA_WITH_HTTP requires FAKELUA_WITH_NET; enabling net")
    set(FAKELUA_WITH_NET ON CACHE BOOL "native net 模块" FORCE)
endif ()
# 派生依赖：IoContext（每 State 一份 event_base）被 net/http/event/mysql/redis 共用，
# 任一开启就需要 libevent；libevent 的 openssl 后端与 crypto/http 一起需要 OpenSSL。
set(FAKELUA_WITH_LIBEVENT OFF)
foreach (_fl_mod NET HTTP EVENT MYSQL REDIS)
    if (FAKELUA_WITH_${_fl_mod})
        set(FAKELUA_WITH_LIBEVENT ON)
    endif ()
endforeach ()
set(FAKELUA_WITH_OPENSSL OFF)
if (FAKELUA_WITH_CRYPTO OR FAKELUA_WITH_HTTP OR FAKELUA_WITH_LIBEVENT)
    set(FAKELUA_WITH_OPENSSL ON)
endif ()
# Boost 只在用它的可选模块开启时才拉超级构建（核心模块已不再依赖 Boost）。
set(FAKELUA_WITH_BOOST OFF)
foreach (_fl_mod URL HTTP JSON CONTAINER CRYPTO SERIALIZE PROCESS)
    if (FAKELUA_WITH_${_fl_mod})
        set(FAKELUA_WITH_BOOST ON)
    endif ()
endforeach ()
message(STATUS "fakelua native modules: "
    "net=${FAKELUA_WITH_NET} http=${FAKELUA_WITH_HTTP} url=${FAKELUA_WITH_URL} "
    "timer=${FAKELUA_WITH_TIMER} runtime=${FAKELUA_WITH_RUNTIME} event=${FAKELUA_WITH_EVENT} "
    "mysql=${FAKELUA_WITH_MYSQL} redis=${FAKELUA_WITH_REDIS} crypto=${FAKELUA_WITH_CRYPTO} "
    "compress=${FAKELUA_WITH_COMPRESS} json=${FAKELUA_WITH_JSON} serialize=${FAKELUA_WITH_SERIALIZE} "
    "protobuf=${FAKELUA_WITH_PROTOBUF} container=${FAKELUA_WITH_CONTAINER} yaml=${FAKELUA_WITH_YAML} "
    "xml=${FAKELUA_WITH_XML} toml=${FAKELUA_WITH_TOML} ini=${FAKELUA_WITH_INI} csv=${FAKELUA_WITH_CSV} "
    "sqlite=${FAKELUA_WITH_SQLITE} process=${FAKELUA_WITH_PROCESS} log=${FAKELUA_WITH_LOG} "
    "random=${FAKELUA_WITH_RANDOM} (libevent=${FAKELUA_WITH_LIBEVENT} "
    "openssl=${FAKELUA_WITH_OPENSSL} boost=${FAKELUA_WITH_BOOST})")

# 外部模块动态化（默认 ON）：可选模块编成独立 .so/.dylib/.dll，State 构造时 dlopen。
# 核心 libfakelua / flua / 自举单 exe 只含 minimal 核心，不链 Boost/OpenSSL/libevent 等；
# 这些外部库及其模块都在对应插件 .so 里，可有可无，不嵌进 exe。
# 第三方系统 .so（libstdc++/libc 等）也不打进 exe，仍由动态链接器解析。
# Windows 静态核心做不出"未定义符号由宿主 exe 满足"的插件（无导入库），强制回退静态。
option(FAKELUA_DYNAMIC_EXTERNAL_MODULES "外部原生模块编为独立动态库，核心运行时动态加载" ON)
if (FAKELUA_DYNAMIC_EXTERNAL_MODULES AND WIN32 AND NOT FAKELUA_BUILD_SHARED)
    message(WARNING "Windows + static core cannot host dynamic external modules; falling back to static linking")
    set(FAKELUA_DYNAMIC_EXTERNAL_MODULES OFF CACHE BOOL "" FORCE)
endif ()
message(STATUS "fakelua dynamic external modules: ${FAKELUA_DYNAMIC_EXTERNAL_MODULES}")

aux_source_directory(compile/bison FAKELUA_SRC_LIST)
aux_source_directory(compile/flex FAKELUA_SRC_LIST)
aux_source_directory(./compile FAKELUA_SRC_LIST)
aux_source_directory(./state FAKELUA_SRC_LIST)
aux_source_directory(./util FAKELUA_SRC_LIST)
aux_source_directory(./fakelua FAKELUA_SRC_LIST)
aux_source_directory(./jit FAKELUA_SRC_LIST)
aux_source_directory(./interp FAKELUA_SRC_LIST)
aux_source_directory(./var FAKELUA_SRC_LIST)
aux_source_directory(./native FAKELUA_SRC_LIST)
# 核心模块（常开）
aux_source_directory(./native/basic FAKELUA_SRC_LIST)
aux_source_directory(./native/io FAKELUA_SRC_LIST)
aux_source_directory(./native/math FAKELUA_SRC_LIST)
aux_source_directory(./native/object FAKELUA_SRC_LIST)
aux_source_directory(./native/os FAKELUA_SRC_LIST)
aux_source_directory(./native/runtime FAKELUA_SRC_LIST)
aux_source_directory(./native/string FAKELUA_SRC_LIST)
aux_source_directory(./native/table FAKELUA_SRC_LIST)
aux_source_directory(./native/utf8 FAKELUA_SRC_LIST)
# 可选模块（按开关）。静态模式编进核心；动态模式只收集源码，稍后按模块
# （net 簇一组）编为插件动态库，核心侧不链接、不注册。
set(FAKELUA_EXT_MODULE_LIST CRYPTO COMPRESS SERIALIZE NET HTTP URL REDIS PROCESS TIMER RUNTIME PROTOBUF MYSQL JSON CSV SQLITE EVENT RANDOM CONTAINER YAML XML TOML INI LOG)
foreach (_fl_mod IN LISTS FAKELUA_EXT_MODULE_LIST)
    if (FAKELUA_WITH_${_fl_mod})
        string(TOLOWER ${_fl_mod} _fl_dir)
        # aux_source_directory 会追加到变量里，每次收集前必须清空。
        set(_fl_ext_dir_srcs "")
        aux_source_directory(${CMAKE_SOURCE_DIR}/libs/${_fl_dir} _fl_ext_dir_srcs)
        set(_fl_srcs ${_fl_ext_dir_srcs})
        if (FAKELUA_DYNAMIC_EXTERNAL_MODULES)
            set(FAKELUA_EXT_SRC_${_fl_mod} ${_fl_srcs})
        else ()
            list(APPEND FAKELUA_SRC_LIST ${_fl_srcs})
        endif ()
    endif ()
endforeach ()
aux_source_directory(./ FAKELUA_SRC_LIST)
include_directories(./)
include_directories(../include)
include_directories(./platform)
include_directories(${CMAKE_SOURCE_DIR}/libs)

if (EMSCRIPTEN)
    # The browser build is interpreter-only: drop the TCC/GCC native-JIT
    # translation units. They include <libtcc.h>/dlfcn and emit/load host
    # machine code, none of which exists in the wasm sandbox. The bytecode
    # interpreter (src/interp) and jit/vm.cpp stay in the list.
    list(FILTER FAKELUA_SRC_LIST EXCLUDE REGEX
        "(^|/)(tcc_jit|tcc_handle|tcc_va_arg|gcc_jit|gcc_handle|gcc_cache|llvm_jit|llvm_handle)\\.cpp$")
endif ()

if (NOT FAKELUA_ENABLE_LLVM)
    list(FILTER FAKELUA_SRC_LIST EXCLUDE REGEX
        "(^|/)(llvm_jit|llvm_handle)\\.cpp$")
endif ()

ProcessorCount(FAKELUA_TINYCC_BUILD_JOBS)
if (NOT FAKELUA_TINYCC_BUILD_JOBS GREATER 0)
    set(FAKELUA_TINYCC_BUILD_JOBS 1)
endif ()

if (NOT EMSCRIPTEN)
set(FAKELUA_TINYCC_GIT_URL "https://github.com/TinyCC/tinycc.git" CACHE STRING "TinyCC git repository URL")
# Pin the previously floating "mob" tip. A caller can still override the tag;
# an old cache that still says "mob" is moved onto this commit.
set(FAKELUA_TINYCC_GIT_TAG "0fb54300b56512754221d80adda85ddb9815bceb" CACHE STRING "TinyCC git branch/tag/commit")
if (FAKELUA_TINYCC_GIT_TAG STREQUAL "mob")
    set(FAKELUA_TINYCC_GIT_TAG "0fb54300b56512754221d80adda85ddb9815bceb" CACHE STRING "TinyCC git branch/tag/commit" FORCE)
endif ()
CPMAddPackage(
        NAME tinycc_src
        GIT_REPOSITORY ${FAKELUA_TINYCC_GIT_URL}
        GIT_TAG ${FAKELUA_TINYCC_GIT_TAG}
        DOWNLOAD_ONLY YES
)
if (NOT tinycc_src_ADDED)
    message(FATAL_ERROR "Failed to fetch TinyCC source from ${FAKELUA_TINYCC_GIT_URL}")
endif ()

set(TINYCC_PREFIX_DIR "${CMAKE_BINARY_DIR}/third_party/tinycc")
set(TINYCC_BUILD_DIR "${CMAKE_BINARY_DIR}/third_party/tinycc_build")
# Create a dedicated include directory for libtcc.h only.
# We can't use either the source dir (Windows case-insensitive FS matches VERSION to <version>
# C++20 header) or the install dir (contains win32 headers wchar.h/time.h that conflict with
# system headers when added as SYSTEM include). So we copy libtcc.h to its own dir.
set(TINYCC_LIBTCC_INCLUDE_DIR "${CMAKE_BINARY_DIR}/third_party/tinycc_include")
include_directories(${TINYCC_LIBTCC_INCLUDE_DIR})
endif () # NOT EMSCRIPTEN

# SQLite3 amalgamation via CPM — compiled directly into fakelua (not a separate static lib)
# to avoid CRT mismatch issues on Windows/MSYS2.
if (FAKELUA_WITH_SQLITE)
    CPMAddPackage(
        NAME sqlite3_amalgamation
        URL https://www.sqlite.org/2024/sqlite-amalgamation-3450000.zip
        DOWNLOAD_ONLY YES
    )
    if (NOT sqlite3_amalgamation_ADDED)
        message(FATAL_ERROR "Failed to fetch SQLite3 amalgamation")
    endif ()
    include_directories(${sqlite3_amalgamation_SOURCE_DIR})
    if (FAKELUA_DYNAMIC_EXTERNAL_MODULES)
        set(FAKELUA_EXT_SRC_SQLITE_AMALG ${sqlite3_amalgamation_SOURCE_DIR}/sqlite3.c)
    else ()
        set(FAKELUA_SRC_LIST ${FAKELUA_SRC_LIST} ${sqlite3_amalgamation_SOURCE_DIR}/sqlite3.c)
    endif ()
endif ()

# INI (inih) — pure C single-file, compile ini.c directly (like sqlite3)
if (FAKELUA_WITH_INI)
    CPMAddPackage(
        NAME inih
        GITHUB_REPOSITORY benhoyt/inih
        GIT_TAG r56
        DOWNLOAD_ONLY YES
    )
    if (NOT inih_ADDED)
        message(FATAL_ERROR "Failed to fetch inih")
    endif ()
    include_directories(${inih_SOURCE_DIR})
    if (FAKELUA_DYNAMIC_EXTERNAL_MODULES)
        set(FAKELUA_EXT_SRC_INI_C ${inih_SOURCE_DIR}/ini.c)
    else ()
        set(FAKELUA_SRC_LIST ${FAKELUA_SRC_LIST} ${inih_SOURCE_DIR}/ini.c)
    endif ()
endif ()

if (FAKELUA_BUILD_SHARED)
    add_library(fakelua SHARED ${FAKELUA_SRC_LIST})
else ()
    add_library(fakelua STATIC ${FAKELUA_SRC_LIST})
endif ()
if (EMSCRIPTEN)
    # Use the native WebAssembly Exception Handling + SjLj proposal for the
    # whole core. The JIT error boundary is built on setjmp/longjmp, and C++
    # throws from CompileString/Call must be catchable by the web entry point.
    # The legacy Emscripten JS exception ABI stubs __Unwind_RaiseException to
    # abort() in optimized builds unless catching is re-enabled, so standard
    # try/catch silently died with "Aborted(undefined)". -fwasm-exceptions
    # gives both working C++ exceptions and wasm-native setjmp/longjmp in one
    # consistent ABI (modern Chromium/Firefox/Safari support it).
    target_compile_options(fakelua PUBLIC "-fwasm-exceptions")
    target_link_options(fakelua PUBLIC "-fwasm-exceptions")
    # The project default adds -g3 globally; DWARF inside the wasm produces
    # 40MB+ bundles and disables full binaryen optimization. Strip it from
    # release web builds (browser stack traces still show function names).
    target_compile_options(fakelua PRIVATE "$<$<CONFIG:Release>:-g0>")
endif ()
target_include_directories(fakelua PRIVATE ${CMAKE_BINARY_DIR}/libs/generated_ext)
# 模块开关同步为源码守卫：注册处用 #ifdef FAKELUA_WITH_<X>。
# 动态模式下核心不定义外部模块宏（State 构造走加载器），插件目标各自定义。
if (FAKELUA_DYNAMIC_EXTERNAL_MODULES)
    target_compile_definitions(fakelua PRIVATE FAKELUA_DYNAMIC_EXTERNAL_MODULES=1)
else ()
    foreach (_fl_mod NET HTTP URL TIMER RUNTIME EVENT MYSQL REDIS CRYPTO COMPRESS JSON SERIALIZE PROTOBUF CONTAINER YAML XML TOML INI CSV SQLITE PROCESS LOG RANDOM)
        if (FAKELUA_WITH_${_fl_mod})
            target_compile_definitions(fakelua PRIVATE FAKELUA_WITH_${_fl_mod}=1)
        endif ()
    endforeach ()
    if (FAKELUA_WITH_LIBEVENT)
        target_compile_definitions(fakelua PRIVATE FAKELUA_WITH_LIBEVENT=1)
    endif ()
    if (FAKELUA_WITH_BOOST AND NOT EMSCRIPTEN)
        # wasm 下不定义全局 FAKELUA_WITH_BOOST：该宏在核心里只影响 exception.cpp 切到
        # Boost.Stacktrace 的 addr2line 后端（_Unwind_Backtrace 在 wasm EH 链接下缺失）与
        # charconv_wrap 的实现选择；web 核心保持已验证的 execinfo/std 路径。数据格式模块
        # （如 json）的 FAKELUA_WITH_JSON 守卫、头路径与 boost_json 依赖由下方逻辑单独传播。
        target_compile_definitions(fakelua PRIVATE FAKELUA_WITH_BOOST=1)
    endif ()
endif ()
if (WIN32 AND FAKELUA_BUILD_SHARED)
    # MinGW ld stops auto-exporting as soon as any linked .a (Boost.Filesystem, …)
    # contains a dllexport symbol, so fakelua APIs never reach libfakelua.dll.a.
    # --export-all-symbols forces this target's objects out; --exclude-libs,ALL
    # keeps Boost archive internals from blowing the 64k PE export cap.
    # WINDOWS_EXPORT_ALL_SYMBOLS is a no-op for Ninja+MinGW (no .def is generated).
    target_link_options(fakelua PRIVATE "-Wl,--export-all-symbols" "-Wl,--exclude-libs,ALL")
endif ()

# When USE_COV is on, expose it to C++ so the GCC JIT path can instrument emitted C
# (host CXXFLAGS alone do not affect the forked `gcc` argv for temp .c → .so).
# FAKELUA_JIT_COV_DIR places JIT temps + .gcno/.gcda under the build tree for lcov.
if (USE_COV)
    target_compile_definitions(fakelua PRIVATE USE_COV=1)
    target_compile_definitions(fakelua PRIVATE "FAKELUA_JIT_COV_DIR=\"${CMAKE_BINARY_DIR}/jit_cov\"")
endif ()

# NativeObject 版本号调试自检：开启后每个对象额外维护内容哈希（仅调试/排障用，默认关闭，
# 默认构建不占这些字段）。配合 NativeObject::SetVersionDebugEnabled / SelfCheck 使用。
option(FAKELUA_NATIVE_OBJECT_DEBUG_HASH "Enable NativeObject version content-hash self-check" OFF)
if (FAKELUA_NATIVE_OBJECT_DEBUG_HASH)
    target_compile_definitions(fakelua PRIVATE FAKELUA_NATIVE_OBJECT_DEBUG_HASH=1)
endif ()

if (EMSCRIPTEN)
    # No host Threads/dl/TinyCC linkage on wasm: the interpreter-only core
    # uses neither dlopen nor the native JIT archives.
    set(TARGET_LIB "")
else ()
find_package(Threads REQUIRED)

if (WIN32)
    # On Windows, TCC installs libtcc.a to PREFIX/libtcc/ instead of PREFIX/lib/
    set(TINYCC_STATIC_LIB "${TINYCC_PREFIX_DIR}/libtcc/libtcc.a")
else ()
    set(TINYCC_STATIC_LIB "${TINYCC_PREFIX_DIR}/lib/libtcc.a")
endif ()

if (WIN32)
    # On Windows (MSYS2/MinGW), TCC's configure auto-detects Windows and generates CONFIG_WIN32=yes.
    # TCC does not support true out-of-source builds, so we copy source to the build directory.
    # We must invoke configure/make through bash since MinGW Makefiles runs commands via CMD.
    # Do NOT use hardcoded paths - let find_program search PATH to find the actual MSYS2 installation.
    find_program(BASH_EXECUTABLE bash)
    if (NOT BASH_EXECUTABLE)
        message(FATAL_ERROR "bash not found. MSYS2 bash is required to build TinyCC on Windows.")
    endif ()
    # Preserve the active MSYS2 subsystem (e.g. UCRT64 or MINGW64) so bash login shell
    # loads the matching MinGW toolchain PATH (where gcc lives) instead of plain MSYS.
    set(FAKELUA_MSYSTEM "$ENV{MSYSTEM}")
    if (NOT FAKELUA_MSYSTEM)
        set(FAKELUA_MSYSTEM "UCRT64")
    endif ()
    # Always use the MSYS2 POSIX mount prefix (e.g. /ucrt64, /mingw64) rather than
    # $ENV{MINGW_PREFIX}, which Windows CMake may receive as a drive path (D:/.../ucrt64)
    # whose ':' breaks colon-delimited POSIX PATH inside bash.
    string(TOLOWER "/${FAKELUA_MSYSTEM}" FAKELUA_MINGW_PREFIX)
    set(MSYS2_BASH ${CMAKE_COMMAND} -E env MSYSTEM=${FAKELUA_MSYSTEM} ${BASH_EXECUTABLE} -l)

    # Windows x64: the freestanding TCC JIT (-nostdlib) never loads libtcc1.a, so the
    # __chkstk helper that TinyCC emits for frames >= 4096 bytes must come from the host.
    # Reuse TinyCC's own win32/lib/chkstk.S: compile it with the MinGW C compiler and
    # archive the object into the installed libtcc.a, which is linked into fakelua and
    # shipped in the packaged core SDK. tcc_handle.cpp binds it via tcc_add_symbol.
    set(FAKELUA_TINYCC_CHKSTK_COMMANDS)
    string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" FAKELUA_TINYCC_HOST_PROC)
    if (WIN32 AND FAKELUA_TINYCC_HOST_PROC MATCHES "^(x86_64|amd64|x64)$")
        set(FAKELUA_TINYCC_CHKSTK_COMMANDS
                COMMAND ${MSYS2_BASH} -c "export PATH='/usr/bin:${FAKELUA_MINGW_PREFIX}/bin:$PATH' && '${CMAKE_CXX_COMPILER}' -c -fPIC '${tinycc_src_SOURCE_DIR}/win32/lib/chkstk.S' -o '${TINYCC_BUILD_DIR}/fakelua_chkstk.o' && '${CMAKE_AR}' rcs '${TINYCC_STATIC_LIB}' '${TINYCC_BUILD_DIR}/fakelua_chkstk.o'"
        )
    endif ()

    ExternalProject_Add(tinycc_external
            SOURCE_DIR ${tinycc_src_SOURCE_DIR}
            BINARY_DIR ${TINYCC_BUILD_DIR}
            CONFIGURE_COMMAND ${CMAKE_COMMAND} -E copy_directory ${tinycc_src_SOURCE_DIR} ${TINYCC_BUILD_DIR}
                COMMAND ${MSYS2_BASH} -c "cd ${TINYCC_BUILD_DIR} && export PATH='/usr/bin:${FAKELUA_MINGW_PREFIX}/bin:$PATH' && ./configure --prefix=${TINYCC_PREFIX_DIR} --enable-static --extra-cflags=-fPIC"
            BUILD_COMMAND ${MSYS2_BASH} -c "cd ${TINYCC_BUILD_DIR} && export PATH='/usr/bin:${FAKELUA_MINGW_PREFIX}/bin:$PATH' && make -j${FAKELUA_TINYCC_BUILD_JOBS}"
            INSTALL_COMMAND ${MSYS2_BASH} -c "cd ${TINYCC_BUILD_DIR} && export PATH='/usr/bin:${FAKELUA_MINGW_PREFIX}/bin:$PATH' && make install"
            COMMAND ${CMAKE_COMMAND} -E make_directory ${TINYCC_LIBTCC_INCLUDE_DIR}
            COMMAND ${CMAKE_COMMAND} -E copy ${TINYCC_PREFIX_DIR}/libtcc/libtcc.h ${TINYCC_LIBTCC_INCLUDE_DIR}/libtcc.h
            ${FAKELUA_TINYCC_CHKSTK_COMMANDS}
            BUILD_BYPRODUCTS ${TINYCC_STATIC_LIB}
    )
else ()
    ExternalProject_Add(tinycc_external
            SOURCE_DIR ${tinycc_src_SOURCE_DIR}
            BINARY_DIR ${TINYCC_BUILD_DIR}
            CONFIGURE_COMMAND ${CMAKE_COMMAND} -E copy_directory ${tinycc_src_SOURCE_DIR} ${TINYCC_BUILD_DIR}
                COMMAND sh -c "cd ${TINYCC_BUILD_DIR} && ./configure --prefix=${TINYCC_PREFIX_DIR} --extra-cflags=-fPIC"
            BUILD_COMMAND make -j${FAKELUA_TINYCC_BUILD_JOBS}
            INSTALL_COMMAND make install
            COMMAND ${CMAKE_COMMAND} -E make_directory ${TINYCC_LIBTCC_INCLUDE_DIR}
            COMMAND ${CMAKE_COMMAND} -E copy ${TINYCC_PREFIX_DIR}/include/libtcc.h ${TINYCC_LIBTCC_INCLUDE_DIR}/libtcc.h
            BUILD_BYPRODUCTS ${TINYCC_STATIC_LIB}
    )
endif ()

if (WIN32)
    set(TARGET_LIB ${TARGET_LIB} ws2_32)
else ()
    set(TARGET_LIB ${TARGET_LIB} Threads::Threads)
    if (NOT APPLE)
        set(TARGET_LIB ${TARGET_LIB} dl m)
    endif ()
endif ()

add_library(tinycc_embedded STATIC IMPORTED GLOBAL)
set_target_properties(tinycc_embedded PROPERTIES IMPORTED_LOCATION ${TINYCC_STATIC_LIB})
add_dependencies(tinycc_embedded tinycc_external)
add_dependencies(fakelua tinycc_external)
set(TARGET_LIB ${TARGET_LIB} tinycc_embedded)
endif () # EMSCRIPTEN / native dependency block

if (USE_COV)
    set(TARGET_LIB ${TARGET_LIB} gcov)
endif ()

# ── Compression libraries via CPM ──

# LZ4
if (FAKELUA_WITH_COMPRESS)
    CPMAddPackage(
        NAME lz4
        GITHUB_REPOSITORY lz4/lz4
        GIT_TAG v1.9.4
        SOURCE_SUBDIR build/cmake
        EXCLUDE_FROM_ALL YES
        OPTIONS
            "BUILD_SHARED_LIBS OFF"
            "CMAKE_POSITION_INDEPENDENT_CODE ON"
            "LZ4_BUILD_CLI OFF"
            "LZ4_BUILD_LEGACY_LZ4C OFF"
    )
    if (NOT lz4_ADDED)
        message(FATAL_ERROR "Failed to fetch LZ4")
    endif ()
    if (FAKELUA_DYNAMIC_EXTERNAL_MODULES)
        list(APPEND FAKELUA_EXT_DEPS_COMPRESS lz4_static)
    else ()
        set(TARGET_LIB ${TARGET_LIB} lz4_static)
    endif ()
endif ()

# zlib — compress 用它，mysql 连接器也复用 zlibstatic（见下方 mariadb 段）。
if (FAKELUA_WITH_COMPRESS OR FAKELUA_WITH_MYSQL)
    CPMAddPackage(
        NAME zlib
        GITHUB_REPOSITORY madler/zlib
        GIT_TAG v1.3.1
        EXCLUDE_FROM_ALL YES
        OPTIONS
            "BUILD_SHARED_LIBS OFF"
            "CMAKE_POSITION_INDEPENDENT_CODE ON"
            "ZLIB_BUILD_EXAMPLES OFF"
    )
    if (NOT zlib_ADDED)
        message(FATAL_ERROR "Failed to fetch zlib")
    endif ()
    # 多插件各自静态链入 zlib 时，隐藏其全局符号，避免 ASan 在
    # compress.so / crypto.so 之间报 deflate_copyright ODR。
    if (TARGET zlibstatic)
        set_target_properties(zlibstatic PROPERTIES
            C_VISIBILITY_PRESET hidden
            VISIBILITY_INLINES_HIDDEN ON)
    endif ()
    if (FAKELUA_DYNAMIC_EXTERNAL_MODULES)
        if (FAKELUA_WITH_COMPRESS)
            list(APPEND FAKELUA_EXT_DEPS_COMPRESS zlibstatic)
        endif ()
        if (FAKELUA_WITH_MYSQL)
            list(APPEND FAKELUA_EXT_DEPS_NET zlibstatic)
        endif ()
    else ()
        set(TARGET_LIB ${TARGET_LIB} zlibstatic)
    endif ()
    if (FAKELUA_DYNAMIC_EXTERNAL_MODULES AND TARGET zlibstatic)
        # OpenSSL/MariaDB 的传递依赖会把系统非 PIC 的 libz.a 链进插件 .so。
        # 改指向本仓库的 PIC zlibstatic。
        foreach (_fl_zt ZLIB::ZLIB ZLIB::zlib)
            if (TARGET ${_fl_zt})
                set_target_properties(${_fl_zt} PROPERTIES
                    IMPORTED_LOCATION "${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_LIBDIR}/libz.a"
                    IMPORTED_LOCATION_RELEASE "${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_LIBDIR}/libz.a")
            endif ()
        endforeach ()
    endif ()

endif ()

# Zstd
if (FAKELUA_WITH_COMPRESS)
    CPMAddPackage(
        NAME zstd
        GITHUB_REPOSITORY facebook/zstd
        GIT_TAG v1.5.6
        SOURCE_SUBDIR build/cmake
        EXCLUDE_FROM_ALL YES
        OPTIONS
            "ZSTD_BUILD_SHARED_LIB OFF"
            "ZSTD_BUILD_PROGRAMS OFF"
            "ZSTD_BUILD_CONTRIB OFF"
            "ZSTD_BUILD_TESTS OFF"
            "ZSTD_DISABLE_ASM ON"
            "BUILD_SHARED_LIBS OFF"
            "CMAKE_POSITION_INDEPENDENT_CODE ON"
    )
    if (NOT zstd_ADDED)
        message(FATAL_ERROR "Failed to fetch zstd")
    endif ()
    if (FAKELUA_DYNAMIC_EXTERNAL_MODULES)
        list(APPEND FAKELUA_EXT_DEPS_COMPRESS libzstd_static)
    else ()
        set(TARGET_LIB ${TARGET_LIB} libzstd_static)
    endif ()
endif ()

# ── Config format libraries via CPM ──

# YAML (yaml-cpp)
if (FAKELUA_WITH_YAML)
    CPMAddPackage(
        NAME yaml_cpp
        GITHUB_REPOSITORY jbeder/yaml-cpp
        GIT_TAG 0.8.0
        EXCLUDE_FROM_ALL YES
        OPTIONS
            "BUILD_SHARED_LIBS OFF"
            "CMAKE_POSITION_INDEPENDENT_CODE ON"
            "YAML_CPP_BUILD_TESTS OFF"
            "YAML_CPP_BUILD_TOOLS OFF"
            "YAML_CPP_BUILD_CONTRIB OFF"
            "YAML_CPP_INSTALL OFF"
    )
    if (NOT yaml_cpp_ADDED)
        message(FATAL_ERROR "Failed to fetch yaml-cpp")
    endif ()
    if (FAKELUA_DYNAMIC_EXTERNAL_MODULES)
        list(APPEND FAKELUA_EXT_DEPS_YAML yaml-cpp::yaml-cpp)
    else ()
        set(TARGET_LIB ${TARGET_LIB} yaml-cpp::yaml-cpp)
    endif ()
endif ()

# XML (pugixml)
if (FAKELUA_WITH_XML)
    CPMAddPackage(
        NAME pugixml
        GITHUB_REPOSITORY zeux/pugixml
        GIT_TAG v1.14
        EXCLUDE_FROM_ALL YES
        OPTIONS
            "BUILD_SHARED_LIBS OFF"
            "CMAKE_POSITION_INDEPENDENT_CODE ON"
    )
    if (NOT pugixml_ADDED)
        message(FATAL_ERROR "Failed to fetch pugixml")
    endif ()
    if (FAKELUA_DYNAMIC_EXTERNAL_MODULES)
        list(APPEND FAKELUA_EXT_DEPS_XML pugixml::pugixml)
    else ()
        set(TARGET_LIB ${TARGET_LIB} pugixml::pugixml)
    endif ()
endif ()

# TOML (toml++) — header-only
if (FAKELUA_WITH_TOML)
    CPMAddPackage(
        NAME tomlplusplus
        GITHUB_REPOSITORY marzer/tomlplusplus
        GIT_TAG v3.4.0
        EXCLUDE_FROM_ALL YES
        OPTIONS
            "BUILD_SHARED_LIBS OFF"
            "CMAKE_POSITION_INDEPENDENT_CODE ON"
    )
    if (NOT tomlplusplus_ADDED)
        message(FATAL_ERROR "Failed to fetch tomlplusplus")
    endif ()
    if (FAKELUA_DYNAMIC_EXTERNAL_MODULES)
        list(APPEND FAKELUA_EXT_DEPS_TOML tomlplusplus::tomlplusplus)
    else ()
        set(TARGET_LIB ${TARGET_LIB} tomlplusplus::tomlplusplus)
    endif ()
endif ()

if (WIN32)
    add_compile_definitions(WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0601 _CRT_SECURE_NO_WARNINGS)
endif()

# OpenSSL for TLS (libevent bufferevent_openssl, libmysqlclient).
#
# Linked statically on purpose: the released shared library must not carry a runtime
# dependency on a particular OpenSSL installation. With the shared libs, the macOS
# dylib gets an absolute path baked in (/opt/homebrew/opt/openssl@N/lib/libssl.N.dylib)
# and fails to load on any machine that does not have that exact Homebrew prefix; the
# Windows DLL likewise dragged in libssl-3-x64.dll / libcrypto-3-x64.dll.
option(FAKELUA_PREFER_STATIC_DEPS "Prefer static third-party libraries where possible" ON)
if (FAKELUA_PREFER_STATIC_DEPS AND NOT MINGW)
    set(OPENSSL_USE_STATIC_LIBS TRUE)
    if (WIN32)
        # Match the static CRT choice when consuming MSVC-built OpenSSL.
        set(OPENSSL_MSVC_STATIC_RT ON)
    endif ()
endif ()
# MinGW keeps the *shared* OpenSSL on purpose (libcrypto-3-x64.dll / libssl-3-x64.dll).
#
# RC4 / Blowfish / DES live in OpenSSL 3's "legacy" provider, which is a loadable module
# (ossl-modules/legacy.dll), not part of libcrypto itself. A static libcrypto can only find
# that module through the MODULESDIR compiled into it, and MSYS2 builds OpenSSL with a MSYS
# path there ("/mingw64/lib/ossl-modules") that Win32 LoadLibrary cannot resolve. Statically
# linking OpenSSL on MinGW therefore makes OSSL_PROVIDER_load("legacy") fail silently and
# breaks crypto.rc4 / blowfish / des (verified: BuildWithWindows, 8 test_crypto failures).
# The shared libcrypto derives its module directory from the DLL location at runtime, so it
# finds legacy.dll. Ship those two DLLs next to libfakelua.dll in the release archive.

if (FAKELUA_WITH_OPENSSL)
    if (WIN32 AND NOT OPENSSL_ROOT_DIR)
        get_filename_component(_fakelua_mingw_bin "${CMAKE_CXX_COMPILER}" DIRECTORY)
        get_filename_component(_fakelua_mingw_root "${_fakelua_mingw_bin}" DIRECTORY)
        if (EXISTS "${_fakelua_mingw_root}/include/openssl/ssl.h")
            set(OPENSSL_ROOT_DIR "${_fakelua_mingw_root}")
            list(APPEND CMAKE_PREFIX_PATH "${_fakelua_mingw_root}")
            message(STATUS "Using OpenSSL from compiler prefix: ${OPENSSL_ROOT_DIR}")
        endif()
    endif()
    find_package(OpenSSL REQUIRED)
# Imported OpenSSL targets live in this directory scope. Mark them global so
# test/ can link them without a second find_package (which would miss the
# MinGW OPENSSL_ROOT_DIR / static-vs-shared policy set above).
set_property(TARGET OpenSSL::SSL PROPERTY IMPORTED_GLOBAL TRUE)
set_property(TARGET OpenSSL::Crypto PROPERTY IMPORTED_GLOBAL TRUE)
find_package(Threads REQUIRED)

if (OPENSSL_USE_STATIC_LIBS)
    # Guard against silently resolving to the shared libs (e.g. a Homebrew keg installed
    # without the .a files), which would reintroduce the hardcoded runtime path.
    # ".dll.a" covers the MinGW/MSVC import libraries of the OpenSSL DLLs.
    set(_fl_openssl_shared "")
    foreach (_fl_ssl_lib OpenSSL::SSL OpenSSL::Crypto)
        get_target_property(_fl_lib_loc ${_fl_ssl_lib} IMPORTED_LOCATION)
        if (_fl_lib_loc MATCHES "\\.(so|dylib|dll\\.a)(\\..*)?$")
            list(APPEND _fl_openssl_shared "${_fl_ssl_lib}=${_fl_lib_loc}")
        endif ()
    endforeach ()
    if (_fl_openssl_shared)
        message(WARNING
                "FAKELUA_PREFER_STATIC_DEPS is ON but OpenSSL resolved to non-static libs: "
                "${_fl_openssl_shared}. The shipped library will depend on OpenSSL at runtime.")
    endif ()
endif ()
endif () # FAKELUA_WITH_OPENSSL
# FindOpenSSL 可能创建/覆盖 ZLIB::ZLIB，指向系统非 PIC libz.a。
# 在 OpenSSL 解析完成后再改到本仓库的 PIC zlibstatic 产物路径。
if (FAKELUA_DYNAMIC_EXTERNAL_MODULES AND TARGET zlibstatic)
    set(_fl_zfile "${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_LIBDIR}/libz.a")
    foreach (_fl_zt ZLIB::ZLIB ZLIB::zlib)
        if (TARGET ${_fl_zt})
            set_target_properties(${_fl_zt} PROPERTIES
                IMPORTED_LOCATION "${_fl_zfile}"
                IMPORTED_LOCATION_RELEASE "${_fl_zfile}"
                IMPORTED_LOCATION_DEBUG "${_fl_zfile}"
                IMPORTED_LOCATION_RELWITHDEBINFO "${_fl_zfile}"
                IMPORTED_LOCATION_MINSIZEREL "${_fl_zfile}")
        endif ()
    endforeach ()
endif ()


# libevent: per-State event_base, driven by runtime.tick() via EVLOOP_NONBLOCK.
if (FAKELUA_WITH_LIBEVENT)
CPMAddPackage(
    NAME libevent
    GITHUB_REPOSITORY libevent/libevent
    GIT_TAG release-2.1.12-stable
    EXCLUDE_FROM_ALL YES
    OPTIONS
        "EVENT__LIBRARY_TYPE STATIC"
        "EVENT__DISABLE_BENCHMARK ON"
        "EVENT__DISABLE_TESTS ON"
        "EVENT__DISABLE_SAMPLES ON"
        "EVENT__DISABLE_REGRESS ON"
        "EVENT__DISABLE_MBEDTLS ON"
        "EVENT__DISABLE_OPENSSL OFF"
        "CMAKE_POSITION_INDEPENDENT_CODE ON"
)
if (NOT TARGET event_core)
    message(FATAL_ERROR "Failed to fetch libevent")
endif ()
if (NOT TARGET event_openssl)
    message(FATAL_ERROR "libevent was built without OpenSSL (event_openssl)")
endif ()
if (libevent_SOURCE_DIR)
    include_directories(${libevent_SOURCE_DIR}/include)
endif ()
if (libevent_BINARY_DIR)
    include_directories(${libevent_BINARY_DIR}/include)
endif ()
endif () # FAKELUA_WITH_LIBEVENT

# hiredis: official Redis C client, async API attached to the State libevent base.
if (FAKELUA_WITH_REDIS)
CPMAddPackage(
    NAME hiredis
    GITHUB_REPOSITORY redis/hiredis
    GIT_TAG v1.2.0
    EXCLUDE_FROM_ALL YES
    OPTIONS
        "DISABLE_TESTS ON"
        "ENABLE_SSL OFF"
        "BUILD_SHARED_LIBS OFF"
        "CMAKE_POSITION_INDEPENDENT_CODE ON"
)
if (NOT TARGET hiredis)
    message(FATAL_ERROR "Failed to fetch hiredis")
endif ()
set_property(TARGET hiredis PROPERTY POSITION_INDEPENDENT_CODE ON)
include_directories(${hiredis_SOURCE_DIR})
endif () # FAKELUA_WITH_REDIS

# libmysqlclient C API via MariaDB Connector/C (static). MYSQL_OPT_NONBLOCK
# lets us wait on mysql_get_socket() with the same libevent base.
# Default DYNAMIC plugins (zstd, pvio_shmem, dialog, ...) call
# INSTALL(TARGETS ... DESTINATION) which CMake 3.31+ rejects for MODULE libs.
# Connector/C's bundled zlib also names its target `zlib`, which collides with
# madler/zlib's shared target; reuse zlibstatic instead.
if (FAKELUA_WITH_MYSQL)
set(ZLIB_FOUND TRUE)
set(ZLIB_LIBRARY zlibstatic)
set(ZLIB_LIBRARIES zlibstatic)
if (zlib_SOURCE_DIR AND zlib_BINARY_DIR)
    set(ZLIB_INCLUDE_DIR "${zlib_SOURCE_DIR};${zlib_BINARY_DIR}")
elseif (zlib_SOURCE_DIR)
    set(ZLIB_INCLUDE_DIR "${zlib_SOURCE_DIR}")
endif ()
CPMAddPackage(
    NAME mariadb_connector_c
    GITHUB_REPOSITORY mariadb-corporation/mariadb-connector-c
    GIT_TAG v3.3.11
    EXCLUDE_FROM_ALL YES
    OPTIONS
        "WITH_SSL OPENSSL"
        "WITH_UNIT_TESTS OFF"
        "WITH_EXTERNAL_ZLIB ON"
        "WITH_CURL OFF"
        "CLIENT_PLUGIN_DIALOG STATIC"
        "CLIENT_PLUGIN_CLIENT_ED25519 STATIC"
        "CLIENT_PLUGIN_CACHING_SHA2_PASSWORD STATIC"
        "CLIENT_PLUGIN_SHA256_PASSWORD STATIC"
        "CLIENT_PLUGIN_AUTH_GSSAPI_CLIENT OFF"
        "CLIENT_PLUGIN_MYSQL_CLEAR_PASSWORD STATIC"
        "CLIENT_PLUGIN_ZSTD OFF"
        "CLIENT_PLUGIN_PVIO_SHMEM STATIC"
        "CLIENT_PLUGIN_REMOTE_IO OFF"
        "BUILD_SHARED_LIBS OFF"
        "CMAKE_POSITION_INDEPENDENT_CODE ON"
)
if (NOT TARGET mariadbclient AND NOT TARGET libmariadb)
    message(FATAL_ERROR "Failed to fetch libmysqlclient (mariadb-connector-c)")
endif ()
if (TARGET mariadbclient)
    set(FAKELUA_MYSQLCLIENT_LIB mariadbclient)
else ()
    set(FAKELUA_MYSQLCLIENT_LIB libmariadb)
endif ()
if (mariadb_connector_c_SOURCE_DIR)
    include_directories(${mariadb_connector_c_SOURCE_DIR}/include)
endif ()
if (mariadb_connector_c_BINARY_DIR)
    include_directories(${mariadb_connector_c_BINARY_DIR}/include)
endif ()
# MariaDB Connector/C typedefs `bool` in ma_global.h. GCC 16 defaults to C23
# where `bool` is a keyword, so force C11 on its objects.
foreach (_fl_mysql_tgt mariadb_obj mariadbclient libmariadb mariadb)
    if (TARGET ${_fl_mysql_tgt})
        target_compile_options(${_fl_mysql_tgt} PRIVATE -std=gnu11)
    endif ()
endforeach ()
endif () # FAKELUA_WITH_MYSQL
# MariaDB / 其内部 find_package(ZLIB) 也可能再次改写 ZLIB::ZLIB。
if (FAKELUA_DYNAMIC_EXTERNAL_MODULES AND TARGET zlibstatic)
    set(_fl_zfile "${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_LIBDIR}/libz.a")
    foreach (_fl_zt ZLIB::ZLIB ZLIB::zlib)
        if (TARGET ${_fl_zt})
            set_target_properties(${_fl_zt} PROPERTIES
                IMPORTED_LOCATION "${_fl_zfile}"
                IMPORTED_LOCATION_RELEASE "${_fl_zfile}"
                IMPORTED_LOCATION_DEBUG "${_fl_zfile}"
                IMPORTED_LOCATION_RELWITHDEBINFO "${_fl_zfile}"
                IMPORTED_LOCATION_MINSIZEREL "${_fl_zfile}")
        endif ()
    endforeach ()
endif ()


# Boost remains for JSON/filesystem/url/etc. No Asio, Beast, Redis, MySQL, Process, Math.
# 只有用到它的可选模块开启时才拉超级构建；核心模块已改走 std，minimal 下不拉 Boost。
if (FAKELUA_WITH_BOOST)
# BOOST_CHARCONV_NO_QUADMATH: Charconv 探测到 libquadmath 会 PUBLIC 链上它；我们只用
# int/double from_chars，不需要 __float128。
set(BOOST_CHARCONV_NO_QUADMATH ON)
# BOOST_INCLUDE_LIBRARIES 必须在 CPMAddPackage 之前 set：CPM OPTIONS 用 foreach(${OPTIONS})
# 展开，分号会被拆成多个参数。
# MSYS2 GCC 16.2.0-9 把 lib/libatomic*.a 从 gcc 包挪进了可选的 libatomic 包。
# Boost.UUID 对所有 GNU 编译器（含 MinGW）默认 INTERFACE 链 -latomic，而其
# std::atomic<state_type> 只在 time_generator_v1 里用到，fakelua 只用 random_generator，
# 因此 MinGW 下找不到 libatomic 时链接 libfakelua_crypto.dll 会报 cannot find -latomic。
# 这里先探测：MinGW 且工具链里没有 libatomic 时，关掉 Boost.UUID 的 -latomic。
# 装了 libatomic 的 MinGW 以及 Linux（libatomic 随 gcc 提供）保持 Boost 默认行为。
if (MINGW AND NOT DEFINED BOOST_UUID_LINK_LIBATOMIC)
    find_library(FAKELUA_MINGW_LIBATOMIC NAMES atomic)
    if (NOT FAKELUA_MINGW_LIBATOMIC)
        set(BOOST_UUID_LINK_LIBATOMIC OFF)
        message(STATUS "MinGW libatomic not found; not linking Boost.UUID against -latomic")
    endif ()
    unset(FAKELUA_MINGW_LIBATOMIC CACHE)
endif ()
set(BOOST_INCLUDE_LIBRARIES system charconv json stacktrace url uuid crc endian algorithm container filesystem serialization nowide hash2)
CPMAddPackage(
    NAME boost
    GITHUB_REPOSITORY boostorg/boost
    GIT_TAG boost-1.90.0
    EXCLUDE_FROM_ALL YES
    # 注意分隔符是空格：这个版本的 CPM 用第一个空格切 key/value，写成 KEY=VALUE 会被
    # 当成一个名叫 "KEY=VALUE" 的变量并赋值 ON，也就是彻底的空操作。
    OPTIONS
        "BUILD_SHARED_LIBS OFF"
        "CMAKE_POSITION_INDEPENDENT_CODE ON"
        "BOOST_CHARCONV_NO_QUADMATH ON"
)
if (NOT boost_ADDED)
    message(FATAL_ERROR "Failed to fetch boost")
endif()
set(BOOST_SOURCE_DIR "${boost_SOURCE_DIR}")
if (EMSCRIPTEN AND TARGET boost_container)
    # 单线程 wasm 构建不启用 -pthread，Boost.Config 因而不定义 BOOST_HAS_PTHREADS，
    # Boost.Container 的 thread_mutex.hpp 会回退到 Windows 临界区分支（__declspec(dllimport)
    # 声明在 em++ 下直接编译失败）。emscripten libc 在非 pthread 模式提供可用的单线程
    # pthread_mutex/pthread_key 实现，强制走 POSIX 分支即可。PUBLIC 让链接 container 的
    # boost_json 等目标的头文件展开保持同一选择。
    target_compile_definitions(boost_container PUBLIC BOOST_HAS_PTHREADS=1)
endif ()

# boost 是超级构建：每个库都是一个子模块，仓库对象在但工作区没铺开的子模块目录是空的。
# superbuild 只给「目录存在」的库加子目录，所以缺谁就报缺谁的 target，补一个又冒出
# 下一个（每次重跑 configure 要几分钟）。这里一次查完并直接给修复命令。
set(_boost_unpopulated "")
foreach(_boost_lib IN LISTS BOOST_INCLUDE_LIBRARIES)
    if (NOT EXISTS "${BOOST_SOURCE_DIR}/libs/${_boost_lib}/include" AND
        NOT EXISTS "${BOOST_SOURCE_DIR}/libs/${_boost_lib}/CMakeLists.txt")
        list(APPEND _boost_unpopulated "${_boost_lib}")
    endif ()
endforeach ()
if (_boost_unpopulated)
    message(FATAL_ERROR
        "Boost submodule workspaces are empty in ${BOOST_SOURCE_DIR}/libs: ${_boost_unpopulated}\n"
        "The CPM cache holds the repository but not the checked-out files. Repair it once with:\n"
        "  cd ${BOOST_SOURCE_DIR} && git submodule update --init --depth 1 --jobs 8 &&"
        " git submodule foreach --recursive 'if [ -e .git ]; then git checkout HEAD -- .; fi'\n"
        "(--recursive is required: nested paths such as libs/numeric/conversion need it too.)")
endif ()
# 目录级 include 列表：静态模式全局生效（老行为），动态模式只加到需要
# Boost 头的插件目标上（核心侧的 __has_include fallback 按宏未定义走 std 路径，
# 且 deps 清单不再被三方头目录污染）。
set(FAKELUA_BOOST_INCLUDE_DIRS
        ${BOOST_SOURCE_DIR}
        ${BOOST_SOURCE_DIR}/libs/system/include
        ${BOOST_SOURCE_DIR}/libs/assert/include
        ${BOOST_SOURCE_DIR}/libs/charconv/include
        ${BOOST_SOURCE_DIR}/libs/json/include
        ${BOOST_SOURCE_DIR}/libs/stacktrace/include
        ${BOOST_SOURCE_DIR}/libs/url/include
        ${BOOST_SOURCE_DIR}/libs/uuid/include
        ${BOOST_SOURCE_DIR}/libs/crc/include
        ${BOOST_SOURCE_DIR}/libs/static_string/include
        ${BOOST_SOURCE_DIR}/libs/logic/include
        ${BOOST_SOURCE_DIR}/libs/type_index/include
        ${BOOST_SOURCE_DIR}/libs/container_hash/include
        ${BOOST_SOURCE_DIR}/libs/compat/include
        ${BOOST_SOURCE_DIR}/libs/config/include
        ${BOOST_SOURCE_DIR}/libs/container/include
        ${BOOST_SOURCE_DIR}/libs/core/include
        ${BOOST_SOURCE_DIR}/libs/describe/include
        ${BOOST_SOURCE_DIR}/libs/endian/include
        ${BOOST_SOURCE_DIR}/libs/algorithm/include
        ${BOOST_SOURCE_DIR}/libs/range/include
        ${BOOST_SOURCE_DIR}/libs/filesystem/include
        ${BOOST_SOURCE_DIR}/libs/intrusive/include
        ${BOOST_SOURCE_DIR}/libs/mp11/include
        ${BOOST_SOURCE_DIR}/libs/optional/include
        ${BOOST_SOURCE_DIR}/libs/throw_exception/include
        ${BOOST_SOURCE_DIR}/libs/variant2/include
        ${BOOST_SOURCE_DIR}/libs/pfr/include
        ${BOOST_SOURCE_DIR}/libs/type_traits/include
        ${BOOST_SOURCE_DIR}/libs/align/include
        ${BOOST_SOURCE_DIR}/libs/detail/include
        ${BOOST_SOURCE_DIR}/libs/smart_ptr/include
        ${BOOST_SOURCE_DIR}/libs/utility/include
        ${BOOST_SOURCE_DIR}/libs/move/include
        ${BOOST_SOURCE_DIR}/libs/function/include
        ${BOOST_SOURCE_DIR}/libs/bind/include
        ${BOOST_SOURCE_DIR}/libs/ref/include
        ${BOOST_SOURCE_DIR}/libs/predef/include
        ${BOOST_SOURCE_DIR}/libs/integer/include
        ${BOOST_SOURCE_DIR}/libs/cstdint/include
        ${BOOST_SOURCE_DIR}/libs/winapi/include
        ${BOOST_SOURCE_DIR}/libs/nowide/include
        ${BOOST_SOURCE_DIR}/libs/hash2/include
        ${BOOST_SOURCE_DIR}/libs/static_assert/include
        ${BOOST_SOURCE_DIR}/libs/exception/include
        ${BOOST_SOURCE_DIR}/libs/iterator/include
        ${BOOST_SOURCE_DIR}/libs/mpl/include
        ${BOOST_SOURCE_DIR}/libs/serialization/include
        ${BOOST_SOURCE_DIR}/libs/any/include
        ${BOOST_SOURCE_DIR}/libs/pool/include
        ${BOOST_SOURCE_DIR}/libs/array/include)
if (NOT FAKELUA_DYNAMIC_EXTERNAL_MODULES)
    target_include_directories(fakelua PRIVATE ${BOOST_SOURCE_DIR}/libs/json/include)
    include_directories(${FAKELUA_BOOST_INCLUDE_DIRS})
endif ()
endif () # FAKELUA_WITH_BOOST

# 按模块开关挑链接目标（原来是全量一条，现在只链启用的）。
# 动态模式下这些三方依赖只记到对应插件的依赖变量，核心 TARGET_LIB 只剩
# tinycc 与系统旗标（已在前文加入），交给文件后半的插件目标链接。
if (FAKELUA_DYNAMIC_EXTERNAL_MODULES)
    if (FAKELUA_WITH_LIBEVENT)
        list(APPEND FAKELUA_EXT_DEPS_NET event_core event_extra event_openssl)
    endif ()
    if (FAKELUA_WITH_REDIS)
        list(APPEND FAKELUA_EXT_DEPS_NET hiredis)
    endif ()
    if (FAKELUA_WITH_MYSQL)
        list(APPEND FAKELUA_EXT_DEPS_NET ${FAKELUA_MYSQLCLIENT_LIB})
    endif ()
    if (FAKELUA_WITH_OPENSSL)
        list(APPEND FAKELUA_EXT_DEPS_NET OpenSSL::SSL OpenSSL::Crypto)
        if (FAKELUA_WITH_CRYPTO)
            list(APPEND FAKELUA_EXT_DEPS_CRYPTO OpenSSL::SSL OpenSSL::Crypto)
        endif ()
    endif ()
    if (FAKELUA_WITH_BOOST)
        # charconv/system 是插件 TU 引用 util 头 boost 路径时的支撑（无引用不拉入）。
        foreach (_fl_bmod NET URL JSON CONTAINER CRYPTO SERIALIZE PROCESS)
            if (FAKELUA_WITH_${_fl_bmod})
                list(APPEND FAKELUA_EXT_DEPS_${_fl_bmod} boost_charconv boost_system)
            endif ()
        endforeach ()
        if (FAKELUA_WITH_JSON)
            list(APPEND FAKELUA_EXT_DEPS_JSON boost_json)
        endif ()
        if (FAKELUA_WITH_HTTP OR FAKELUA_WITH_URL)
            list(APPEND FAKELUA_EXT_DEPS_NET Boost::url)
            list(APPEND FAKELUA_EXT_DEPS_URL Boost::url)
        endif ()
        if (FAKELUA_WITH_CRYPTO)
            list(APPEND FAKELUA_EXT_DEPS_CRYPTO Boost::uuid Boost::crc Boost::hash2 Boost::algorithm)
        endif ()
        if (FAKELUA_WITH_CONTAINER)
            list(APPEND FAKELUA_EXT_DEPS_CONTAINER Boost::container)
        endif ()
        if (FAKELUA_WITH_SERIALIZE)
            list(APPEND FAKELUA_EXT_DEPS_SERIALIZE Boost::serialization)
        endif ()
        if (FAKELUA_WITH_PROCESS)
            list(APPEND FAKELUA_EXT_DEPS_PROCESS Boost::filesystem Boost::nowide)
        endif ()
    endif ()
    if (WIN32)
        list(APPEND FAKELUA_EXT_DEPS_NET crypt32 bcrypt ws2_32)
        if (FAKELUA_WITH_CRYPTO)
            list(APPEND FAKELUA_EXT_DEPS_CRYPTO crypt32 bcrypt)
        endif ()
    endif ()
    # 动态核心保持 minimal（AOT/package 只允许 libfakelua.a + libtcc.a），
    # 异常栈回溯走 std::stacktrace（见下方 stdc++exp），不把 Boost.Stacktrace 写进 TARGET_LIB。
else ()
    # 按模块开关挑链接目标（原来是全量一条，现在只链启用的）。
    if (FAKELUA_WITH_LIBEVENT)
        set(TARGET_LIB ${TARGET_LIB} event_core event_extra event_openssl)
    endif ()
    if (FAKELUA_WITH_REDIS)
        set(TARGET_LIB ${TARGET_LIB} hiredis)
    endif ()
    if (FAKELUA_WITH_MYSQL)
        set(TARGET_LIB ${TARGET_LIB} ${FAKELUA_MYSQLCLIENT_LIB})
    endif ()
    if (FAKELUA_WITH_OPENSSL)
        set(TARGET_LIB ${TARGET_LIB} OpenSSL::SSL OpenSSL::Crypto)
    endif ()
    if (NOT EMSCRIPTEN)
        # Emscripten provides its own single-threaded runtime; the
        # Threads::Threads imported target does not exist there.
        set(TARGET_LIB ${TARGET_LIB} Threads::Threads)
    endif ()
    if (FAKELUA_WITH_BOOST)
        if (EMSCRIPTEN)
            # wasm 异常模型下 addr2line 后端的 _Unwind_Backtrace 无法链接，Nowide 又只有
            # Windows 分支在用；只保留数据格式模块实际需要的 Boost 库。
            set(TARGET_LIB ${TARGET_LIB} boost_charconv boost_system)
        else ()
            # charconv/system/stacktrace 给核心的 fallback 路径（无 Boost 时改走 std 实现）；
            # filesystem/nowide 只剩 process 在用。
            set(TARGET_LIB ${TARGET_LIB} boost_charconv boost_system Boost::stacktrace Boost::nowide)
        endif ()
        if (FAKELUA_WITH_JSON)
            set(TARGET_LIB ${TARGET_LIB} boost_json)
        endif ()
        if (FAKELUA_WITH_HTTP OR FAKELUA_WITH_URL)
            set(TARGET_LIB ${TARGET_LIB} Boost::url)
        endif ()
        if (FAKELUA_WITH_CRYPTO)
            set(TARGET_LIB ${TARGET_LIB} Boost::uuid Boost::crc Boost::hash2 Boost::algorithm)
        endif ()
        if (FAKELUA_WITH_CONTAINER)
            set(TARGET_LIB ${TARGET_LIB} Boost::container)
        endif ()
        if (FAKELUA_WITH_SERIALIZE)
            set(TARGET_LIB ${TARGET_LIB} Boost::serialization)
        endif ()
        if (FAKELUA_WITH_PROCESS)
            set(TARGET_LIB ${TARGET_LIB} Boost::filesystem Boost::nowide)
        endif ()
    endif ()
    if (WIN32)
        set(TARGET_LIB ${TARGET_LIB} crypt32 bcrypt ws2_32)
    endif()
endif ()

if (FAKELUA_ENABLE_LLVM)
    # Distro packages live under /usr/lib/llvm-<ver>. Homebrew LLVM is keg-only,
    # so its CMake configs are not on the default prefix unless hinted here.
    set(_fl_llvm_hints
            /usr/lib/llvm-19/lib/cmake/llvm
            /usr/lib/llvm-18/lib/cmake/llvm
            /usr/lib/llvm-20/lib/cmake/llvm
            /opt/homebrew/opt/llvm@19/lib/cmake/llvm
            /usr/local/opt/llvm@19/lib/cmake/llvm
            /opt/homebrew/opt/llvm/lib/cmake/llvm
            /usr/local/opt/llvm/lib/cmake/llvm)
    set(_fl_clang_hints
            /usr/lib/llvm-19/lib/cmake/clang
            /usr/lib/llvm-18/lib/cmake/clang
            /usr/lib/llvm-20/lib/cmake/clang
            /opt/homebrew/opt/llvm@19/lib/cmake/clang
            /usr/local/opt/llvm@19/lib/cmake/clang
            /opt/homebrew/opt/llvm/lib/cmake/clang
            /usr/local/opt/llvm/lib/cmake/clang)
    find_package(LLVM REQUIRED CONFIG HINTS ${_fl_llvm_hints})
    find_package(Clang REQUIRED CONFIG HINTS ${_fl_clang_hints})
    if (NOT TARGET zstd::libzstd_shared)
        add_library(zstd::libzstd_shared INTERFACE IMPORTED)
        if (TARGET zstd::libzstd_static)
            set_target_properties(zstd::libzstd_shared PROPERTIES INTERFACE_LINK_LIBRARIES zstd::libzstd_static)
        elseif (TARGET libzstd_static)
            set_target_properties(zstd::libzstd_shared PROPERTIES INTERFACE_LINK_LIBRARIES libzstd_static)
        else ()
            set_target_properties(zstd::libzstd_shared PROPERTIES INTERFACE_LINK_LIBRARIES zstd)
        endif ()
    endif ()
    message(STATUS "FAKELUA_ENABLE_LLVM=ON: LLVM ${LLVM_PACKAGE_VERSION} (${LLVM_DIR}), Clang (${Clang_DIR})")
    target_compile_definitions(fakelua PUBLIC FAKELUA_ENABLE_LLVM=1)
    target_include_directories(fakelua PRIVATE ${LLVM_INCLUDE_DIRS} ${CLANG_INCLUDE_DIRS})
    # Always link Clang and LLVM statically so flua and selfhost AOT binaries
    # have zero runtime dependency on distro/Homebrew libLLVM or libclang-cpp.
    # Distro and Homebrew packages are built with LLVM_LINK_LLVM_DYLIB=ON, which
    # records the shared `LLVM` target inside every static `clang*` target's
    # INTERFACE_LINK_LIBRARIES. Strip `LLVM`/`clang-cpp` from the transitive
    # clang* targets so CMake links purely against static libclang*.a + libLLVM*.a.
    set(_fl_clang_roots clangFrontend clangCodeGen clangDriver clangBasic)
    set(_fl_clang_queue ${_fl_clang_roots})
    set(_fl_clang_seen "")
    while (_fl_clang_queue)
        list(POP_FRONT _fl_clang_queue _fl_ct)
        list(FIND _fl_clang_seen "${_fl_ct}" _fl_ct_pos)
        if (NOT _fl_ct_pos EQUAL -1)
            continue()
        endif ()
        list(APPEND _fl_clang_seen "${_fl_ct}")
        if (TARGET "${_fl_ct}")
            get_target_property(_fl_ct_ilink "${_fl_ct}" INTERFACE_LINK_LIBRARIES)
            if (_fl_ct_ilink)
                set(_fl_ct_clean "")
                foreach (_fl_ce IN LISTS _fl_ct_ilink)
                    if (_fl_ce STREQUAL "LLVM" OR _fl_ce STREQUAL "clang-cpp")
                        continue()
                    endif ()
                    list(APPEND _fl_ct_clean "${_fl_ce}")
                    if (_fl_ce MATCHES "^clang" AND TARGET "${_fl_ce}")
                        list(APPEND _fl_clang_queue "${_fl_ce}")
                    endif ()
                endforeach ()
                set_target_properties("${_fl_ct}" PROPERTIES INTERFACE_LINK_LIBRARIES "${_fl_ct_clean}")
            endif ()
        endif ()
    endwhile ()
    set(_fl_llvm_components core orcjit native coverage lto)
    if (TARGET LLVMFrontendDriver)
        list(APPEND _fl_llvm_components frontenddriver)
    endif ()
    if (TARGET LLVMFrontendHLSL)
        list(APPEND _fl_llvm_components frontendhlsl)
    endif ()
    llvm_map_components_to_libnames(_fl_llvm_libs ${_fl_llvm_components})
    # Debian/Ubuntu builds LLVM with Polly in Extension.def, so LLVMExtensions
    # depends on Polly (libPolly.a from optional libpolly-*-dev). If libPolly.a
    # is not installed, drop Polly from LLVMExtensions and provide a no-op
    # getPollyPluginInfo() stub in llvm_handle.cpp (JIT_LLVM never enables Polly).
    if (TARGET LLVMExtensions AND TARGET Polly)
        set(_fl_polly_loc "")
        foreach (_fl_pprop IMPORTED_LOCATION IMPORTED_LOCATION_RELWITHDEBINFO IMPORTED_LOCATION_RELEASE IMPORTED_LOCATION_NOCONFIG IMPORTED_LOCATION_DEBUG)
            get_target_property(_fl_ploc Polly ${_fl_pprop})
            if (_fl_ploc)
                set(_fl_polly_loc "${_fl_ploc}")
                break()
            endif ()
        endforeach ()
        if (NOT _fl_polly_loc OR NOT EXISTS "${_fl_polly_loc}")
            get_target_property(_fl_ext_ilink LLVMExtensions INTERFACE_LINK_LIBRARIES)
            if (_fl_ext_ilink)
                list(REMOVE_ITEM _fl_ext_ilink Polly)
                set_target_properties(LLVMExtensions PROPERTIES INTERFACE_LINK_LIBRARIES "${_fl_ext_ilink}")
            endif ()
            target_compile_definitions(fakelua PRIVATE FAKELUA_LLVM_POLLY_STUB=1)
        endif ()
    endif ()
    set(TARGET_LIB ${TARGET_LIB} ${_fl_clang_roots} ${_fl_llvm_libs})
    # LLVMSupport 的接口依赖写的是 ZLIB::ZLIB。启用 mysql 时本仓库把 ZLIB_LIBRARY 设成
    # zlibstatic，LLVM 的 find_package(ZLIB) 便让 ZLIB::ZLIB 指向 zlibstatic 产出的 libz.a，
    # 但链接 fakelua 时并不会先构建 zlibstatic（Makefile 下报 No rule to make target）。
    # 直接把 LLVMSupport 的 ZLIB::ZLIB 换成 zlibstatic 目标，既保证构建顺序也链接同一份 PIC zlib。
    if (TARGET LLVMSupport AND TARGET zlibstatic)
        get_target_property(_fl_sup_ilink LLVMSupport INTERFACE_LINK_LIBRARIES)
        if (_fl_sup_ilink)
            set(_fl_sup_new "")
            foreach (_fl_se IN LISTS _fl_sup_ilink)
                if (_fl_se STREQUAL "ZLIB::ZLIB")
                    list(APPEND _fl_sup_new zlibstatic)
                else ()
                    list(APPEND _fl_sup_new "${_fl_se}")
                endif ()
            endforeach ()
            set_target_properties(LLVMSupport PROPERTIES INTERFACE_LINK_LIBRARIES "${_fl_sup_new}")
        endif ()
    endif ()
endif ()

if (FAKELUA_BUILD_SHARED)
    target_link_libraries(fakelua PRIVATE ${TARGET_LIB})
else ()
    # 静态库进 export 时，PRIVATE 依赖会被要求一并导出，而第三方多是 CPM
    # 构建树目标（无法导出，configure 直接报错）。静态形态只在构建树内使用
    # （flua/AOT 链接静态库），故依赖只写 BUILD_INTERFACE，不进安装接口；
    # 安装出的 .a 需消费者自行补齐第三方依赖（打包成自包含静态包是后续工作）。
    target_link_libraries(fakelua PRIVATE $<BUILD_INTERFACE:${TARGET_LIB}>)
endif ()

# MinGW runtime: drop libgcc_s_seh-1.dll and libwinpthread-1.dll from the shipped DLL.
#
# libstdc++ is deliberately NOT statically linked. include/fakelua.h exposes STL types
# across the ABI boundary (std::string returned by value, std::vector<std::pair<...>>),
# and ViToString() is implemented inline in that header — so host and library must share
# one copy of libstdc++. Statically linking it would give each side its own copy and
# corrupt the heap whenever a std::string crosses the boundary.
# libgcc / winpthread are pure C-level runtimes with no such ABI surface, so they are safe.
if (FAKELUA_PREFER_STATIC_DEPS AND MINGW)
    target_link_options(fakelua PRIVATE
            -static-libgcc
            -Wl,-Bstatic -lwinpthread -Wl,-Bdynamic)
endif ()

target_include_directories(fakelua PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/fakelua>
)

# 外部模块插件目标在 libs/CMakeLists.txt（与 test 同级）。这里把收集到的源码、
# 依赖和头搜索路径交给父作用域。
get_property(FAKELUA_BUILD_INCLUDE_DIRS DIRECTORY PROPERTY INCLUDE_DIRECTORIES)
set(FAKELUA_BUILD_INCLUDE_DIRS ${FAKELUA_BUILD_INCLUDE_DIRS} PARENT_SCOPE)
set(FAKELUA_DYNAMIC_EXTERNAL_MODULES ${FAKELUA_DYNAMIC_EXTERNAL_MODULES} PARENT_SCOPE)
set(FAKELUA_WITH_LIBEVENT ${FAKELUA_WITH_LIBEVENT} PARENT_SCOPE)
set(FAKELUA_WITH_OPENSSL ${FAKELUA_WITH_OPENSSL} PARENT_SCOPE)
set(FAKELUA_WITH_BOOST ${FAKELUA_WITH_BOOST} PARENT_SCOPE)
set(FAKELUA_EXT_MODULE_LIST ${FAKELUA_EXT_MODULE_LIST} PARENT_SCOPE)
set(FAKELUA_BOOST_INCLUDE_DIRS ${FAKELUA_BOOST_INCLUDE_DIRS} PARENT_SCOPE)
set(FAKELUA_MYSQLCLIENT_LIB ${FAKELUA_MYSQLCLIENT_LIB} PARENT_SCOPE)
set(FAKELUA_EXT_SRC_SQLITE_AMALG ${FAKELUA_EXT_SRC_SQLITE_AMALG} PARENT_SCOPE)
set(FAKELUA_EXT_SRC_INI_C ${FAKELUA_EXT_SRC_INI_C} PARENT_SCOPE)
foreach (_fl_mod IN LISTS FAKELUA_EXT_MODULE_LIST)
    set(FAKELUA_EXT_SRC_${_fl_mod} ${FAKELUA_EXT_SRC_${_fl_mod}} PARENT_SCOPE)
    set(FAKELUA_EXT_DEPS_${_fl_mod} ${FAKELUA_EXT_DEPS_${_fl_mod}} PARENT_SCOPE)
endforeach ()

# AOT 链接依赖清单：flua --aot 在运行时按它拼链接行（仅静态构建生成，放在 flua 旁边）。
# 格式逐行 KEY=VALUE：INCLUDE_DIR（可多行）/ DEFINE / LIBRARY（归档路径，顺序即链接顺序，
# fakelua 本身放最后）/ LIBFLAG（-l 或 -pthread 这类系统旗标）。
# INTERFACE 目标（纯头文件 Boost 库等）没有归档，用 genex 条件跳过。
if (NOT FAKELUA_BUILD_SHARED)
    set(_fl_aot_deps "# fakelua AOT link deps (generated for static builds; consumed by flua --aot)\n")
    # fakelua 本身必须排在最前面：它引用依赖符号，归档单遍扫描时依赖在它后面才拉得进来。
    string(APPEND _fl_aot_deps "LIBRARY=$<TARGET_FILE:fakelua>\n")
    string(APPEND _fl_aot_deps "INCLUDE_DIR=${CMAKE_CURRENT_SOURCE_DIR}\n")
    string(APPEND _fl_aot_deps "INCLUDE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/../include\n")
    string(APPEND _fl_aot_deps "INCLUDE_DIR=${CMAKE_BINARY_DIR}/generated\n")
    # src/ 目录的全部包含目录（platform 的 FlexLexer.h、Boost 各子库头、libevent 构建头等）：
    # 胶水代码 include 了 state.h 链条，缺任何一个都会在没有系统头的地方编译失败。
    get_property(_fl_inc_dirs DIRECTORY PROPERTY INCLUDE_DIRECTORIES)
    foreach (_fl_inc IN LISTS _fl_inc_dirs)
        if (FAKELUA_DYNAMIC_EXTERNAL_MODULES)
            # 动态模式只保留核心表头：src/include/generated/tinycc 头已进包，
            # 其余三方头（Boost/libevent/sqlite 等）是插件 .so 内部所需，
            # 进发行清单只会把绝对路径带进包、破坏可搬迁性。
            string(FIND "${_fl_inc}" "${CMAKE_CURRENT_SOURCE_DIR}" _fl_inc_pos)
            if (NOT _fl_inc_pos EQUAL 0
                AND NOT _fl_inc STREQUAL "${CMAKE_BINARY_DIR}/generated"
                AND NOT _fl_inc STREQUAL "${TINYCC_LIBTCC_INCLUDE_DIR}")
                continue()
            endif ()
        endif ()
        string(APPEND _fl_aot_deps "INCLUDE_DIR=${_fl_inc}\n")
    endforeach ()
    # 动态模式下外部模块在插件 .so 里，核心 AOT 清单不写 FAKELUA_WITH_*，避免单 exe 误以为静态嵌入。
    if (NOT FAKELUA_DYNAMIC_EXTERNAL_MODULES)
        foreach (_fl_mod NET HTTP URL TIMER RUNTIME EVENT MYSQL REDIS CRYPTO COMPRESS JSON SERIALIZE PROTOBUF CONTAINER YAML XML TOML INI CSV SQLITE PROCESS LOG RANDOM)
            if (FAKELUA_WITH_${_fl_mod})
                string(APPEND _fl_aot_deps "DEFINE=FAKELUA_WITH_${_fl_mod}=1\n")
            endif ()
        endforeach ()
        if (FAKELUA_WITH_LIBEVENT)
            string(APPEND _fl_aot_deps "DEFINE=FAKELUA_WITH_LIBEVENT=1\n")
        endif ()
        if (FAKELUA_WITH_BOOST)
            string(APPEND _fl_aot_deps "DEFINE=FAKELUA_WITH_BOOST=1\n")
        endif ()
    endif ()
    set(_fl_seen "")
    set(_fl_seen_flags "")
    foreach (_fl_dep IN LISTS TARGET_LIB)
        if (_fl_dep STREQUAL "Threads::Threads")
            list(FIND _fl_seen_flags "-pthread" _fl_flag_pos)
            if (_fl_flag_pos EQUAL -1)
                list(APPEND _fl_seen_flags "-pthread")
                string(APPEND _fl_aot_deps "LIBFLAG=-pthread\n")
            endif ()
        elseif (TARGET ${_fl_dep})
            # INTERFACE 目标（pugixml::pugixml、event_core、Boost::* 等）本身没有归档，
            # 顺着 INTERFACE_LINK_LIBRARIES 展开，找到背后的真库目标再写路径；
            # 非 INTERFACE 目标直接写。展开在配置期做，输出行只剩具体归档路径。
            # 此外还要跟 LINK_LIBRARIES：静态库的 PRIVATE 依赖（如 boost_stacktrace_backtrace
            # 的纯库名 backtrace）只在最终链接时才需要，接口里看不到，必须补上。
            set(_fl_queue ${_fl_dep})
            while (_fl_queue)
                list(POP_FRONT _fl_queue _fl_t)
                list(FIND _fl_seen ${_fl_t} _fl_seen_pos)
                if (NOT _fl_seen_pos EQUAL -1)
                    continue()
                endif ()
                list(APPEND _fl_seen ${_fl_t})
                if (NOT TARGET ${_fl_t})
                    # 非目标条目：纯库名（boost_stacktrace_backtrace 的 backtrace）补 -l，
                    # 绝对路径直写，旗标原样带过；其余（genex 等）跳过。
                    # OpenSSL/MariaDB 常带出 -lz/-lzstd；优先改用仓库 PIC 静态归档，
                    # 避免 AOT 依赖系统 libzstd.so（第三方 .so 不打进 exe，也不强求机器上有开发包）。
                    if (_fl_t MATCHES "^/")
                        if (TARGET zlibstatic AND _fl_t MATCHES "/libz\\.a$")
                            string(APPEND _fl_aot_deps "LIBRARY=$<TARGET_FILE:zlibstatic>\n")
                        elseif (TARGET libzstd_static AND _fl_t MATCHES "/libzstd\\.a$")
                            string(APPEND _fl_aot_deps "LIBRARY=$<TARGET_FILE:libzstd_static>\n")
                        elseif (_fl_t MATCHES "\\.(so(\\.[0-9]+)*|dylib)$")
                            get_filename_component(_fl_so_name "${_fl_t}" NAME)
                            string(REGEX REPLACE "^lib([^.]+)\\..*$" "-l\\1" _fl_so_flag "${_fl_so_name}")
                            list(FIND _fl_seen_flags "${_fl_so_flag}" _fl_flag_pos)
                            if (_fl_flag_pos EQUAL -1)
                                list(APPEND _fl_seen_flags "${_fl_so_flag}")
                                string(APPEND _fl_aot_deps "LIBFLAG=${_fl_so_flag}\n")
                            endif ()
                        else ()
                            string(APPEND _fl_aot_deps "LIBRARY=${_fl_t}\n")
                        endif ()
                    elseif (_fl_t STREQUAL "-lzstd" OR _fl_t STREQUAL "zstd")
                        if (TARGET libzstd_static)
                            string(APPEND _fl_aot_deps "LIBRARY=$<TARGET_FILE:libzstd_static>\n")
                        else ()
                            string(APPEND _fl_aot_deps "LIBFLAG=-lzstd\n")
                        endif ()
                    elseif (_fl_t STREQUAL "-lz" OR _fl_t STREQUAL "z")
                        if (TARGET zlibstatic)
                            string(APPEND _fl_aot_deps "LIBRARY=$<TARGET_FILE:zlibstatic>\n")
                        else ()
                            string(APPEND _fl_aot_deps "LIBFLAG=-lz\n")
                        endif ()
                    elseif (_fl_t MATCHES "^-")
                        string(APPEND _fl_aot_deps "LIBFLAG=${_fl_t}\n")
                    elseif (_fl_t MATCHES "^[A-Za-z0-9_.-]+$")
                        string(APPEND _fl_aot_deps "LIBFLAG=-l${_fl_t}\n")
                    endif ()
                    continue()
                endif ()
                # 别名先解到真目标：别名上查 LINK_LIBRARIES 等属性会拿到 NOTFOUND。
                get_target_property(_fl_real_t ${_fl_t} ALIASED_TARGET)
                if (_fl_real_t)
                    set(_fl_t ${_fl_real_t})
                    list(FIND _fl_seen ${_fl_t} _fl_seen_pos)
                    if (NOT _fl_seen_pos EQUAL -1)
                        continue()
                    endif ()
                    list(APPEND _fl_seen ${_fl_t})
                endif ()
                get_target_property(_fl_t_type ${_fl_t} TYPE)
                if (NOT _fl_t_type STREQUAL "INTERFACE_LIBRARY")
                    # 系统共享库导入目标（如 LLVMSupport 带出的 ZLIB::ZLIB、zstd::libzstd_shared、
                    # LibXml2::LibXml2 等）不应以 LIBRARY= 进归档清单，转为系统 LIBFLAG=-l<name>。
                    set(_fl_t_loc "")
                    foreach (_fl_loc_prop IMPORTED_LOCATION IMPORTED_LOCATION_RELEASE IMPORTED_LOCATION_RELWITHDEBINFO IMPORTED_LOCATION_NOCONFIG IMPORTED_LOCATION_DEBUG)
                        get_target_property(_fl_try_loc ${_fl_t} ${_fl_loc_prop})
                        if (_fl_try_loc)
                            set(_fl_t_loc "${_fl_try_loc}")
                            break()
                        endif ()
                    endforeach ()
                    if (FAKELUA_DYNAMIC_EXTERNAL_MODULES AND (_fl_t STREQUAL "zstd::libzstd_static" OR _fl_t STREQUAL "libzstd_static" OR _fl_t_loc MATCHES "/libzstd\\.a$"))
                        list(FIND _fl_seen_flags "-lzstd" _fl_flag_pos)
                        if (_fl_flag_pos EQUAL -1)
                            list(APPEND _fl_seen_flags "-lzstd")
                            string(APPEND _fl_aot_deps "LIBFLAG=-lzstd\n")
                        endif ()
                    elseif (_fl_t_type STREQUAL "SHARED_LIBRARY" OR _fl_t_loc MATCHES "\\.(so(\\.[0-9]+)*|dylib|tbd)$")
                        get_filename_component(_fl_so_name "${_fl_t_loc}" NAME)
                        if (_fl_so_name MATCHES "^lib([^.]+)\\..*$")
                            string(REGEX REPLACE "^lib([^.]+)\\..*$" "-l\\1" _fl_so_flag "${_fl_so_name}")
                            list(FIND _fl_seen_flags "${_fl_so_flag}" _fl_flag_pos)
                            if (_fl_flag_pos EQUAL -1)
                                list(APPEND _fl_seen_flags "${_fl_so_flag}")
                                string(APPEND _fl_aot_deps "LIBFLAG=${_fl_so_flag}\n")
                            endif ()
                        endif ()
                    else ()
                        string(APPEND _fl_aot_deps "LIBRARY=$<TARGET_FILE:${_fl_t}>\n")
                    endif ()
                endif ()
                foreach (_fl_prop LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
                    get_target_property(_fl_ilink ${_fl_t} ${_fl_prop})
                    if (_fl_ilink)
                        foreach (_fl_e IN LISTS _fl_ilink)
                            string(REGEX REPLACE "^\\$<LINK_ONLY:(.*)>$" "\\1" _fl_e "${_fl_e}")
                            string(REGEX REPLACE "^\\$<BUILD_INTERFACE:(.*)>$" "\\1" _fl_e "${_fl_e}")
                            list(APPEND _fl_queue ${_fl_e})
                        endforeach ()
                    endif ()
                endforeach ()
            endwhile ()
        else ()
            string(APPEND _fl_aot_deps "LIBFLAG=-l${_fl_dep}\n")
        endif ()
    endforeach ()
    if (FAKELUA_DYNAMIC_EXTERNAL_MODULES)
        # 插件 .so 的核心符号由宿主可执行文件满足：生成程序必须导出动态符号表。
        if (APPLE)
            string(APPEND _fl_aot_deps "LIBFLAG=-Wl,-export_dynamic\n")
        elseif (NOT WIN32)
            string(APPEND _fl_aot_deps "LIBFLAG=-Wl,-E\n")
        endif ()
    endif ()
    file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_BINDIR}/fakelua_aot_deps.txt" CONTENT "${_fl_aot_deps}")
else ()
    # 切回共享构建时删掉上次静态配置留下的 deps 文件，避免 shared flua 误以为可 AOT。
    file(REMOVE "${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_BINDIR}/fakelua_aot_deps.txt")
endif ()

set_target_properties(fakelua PROPERTIES
    VERSION 2.1.0
    SOVERSION 2
    INSTALL_NAME_DIR "${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_LIBDIR}"
)

if (NOT EMSCRIPTEN)
install(TARGETS fakelua
    EXPORT fakeluaTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)
endif ()

include(${CMAKE_CURRENT_SOURCE_DIR}/../cmake/JitCacheIdentity.cmake)
