cmake_minimum_required(VERSION 3.5 FATAL_ERROR)

project(test)

#add gtest
CPMAddPackage(
        NAME googletest
        GITHUB_REPOSITORY google/googletest
        GIT_TAG v1.17.0
        VERSION 1.17.0
        OPTIONS
        "INSTALL_GTEST OFF"
        "gtest_force_shared_crt ON"
)

file(GLOB TEST_SRC_LIST "*.cpp")
# 模块关掉（FAKELUA_WITH_<X>=OFF 或 FAKELUA_MINIMAL=ON）时对应测试源不编译：
# 它依赖的注册函数、Lua 模块、第三方头都不在，留着编不过、编过也跑不过。
set(_fl_test_module_map
    COMPRESS:test_compress.cpp
    CONTAINER:test_container.cpp
    CRYPTO:test_crypto.cpp
    CSV:test_csv.cpp
    EVENT:test_event.cpp
    HTTP:test_http.cpp
    INI:test_ini.cpp
    JSON:test_json.cpp
    LOG:test_log.cpp
    MYSQL:test_mysql.cpp
    NET:test_net.cpp
    PROCESS:test_process.cpp
    PROTOBUF:test_protobuf.cpp
    RANDOM:test_random.cpp
    REDIS:test_redis.cpp
    RUNTIME:test_runtime.cpp
    SERIALIZE:test_serialize.cpp
    SQLITE:test_sqlite.cpp
    TIMER:test_timer.cpp
    TOML:test_toml.cpp
    URL:test_url.cpp
    XML:test_xml.cpp
    YAML:test_yaml.cpp
)
foreach (_fl_entry IN LISTS _fl_test_module_map)
    string(REPLACE ":" ";" _fl_pair "${_fl_entry}")
    list(GET _fl_pair 0 _fl_mod)
    list(GET _fl_pair 1 _fl_file)
    if (NOT FAKELUA_WITH_${_fl_mod})
        list(REMOVE_ITEM TEST_SRC_LIST ${CMAKE_CURRENT_SOURCE_DIR}/${_fl_file})
    endif ()
endforeach ()
include_directories(./)
include_directories(../include)
include_directories(../src)
include_directories(../src/platform)
# Boost.JSON include for unit tests（FAKELUA_WITH_BOOST 是 src/ 作用域的派生变量，
# 兄弟目录 test/ 看不到，这里用缓存开关 FAKELUA_WITH_JSON 直接判定。）
if (FAKELUA_WITH_JSON)
    include_directories(${BOOST_SOURCE_DIR}/libs/json/include)
endif ()

find_package(PkgConfig QUIET)
set(LUA_FOUND FALSE)
if (PkgConfig_FOUND)
    # Try different Lua versions
    pkg_check_modules(LUA54 QUIET lua5.4)
    if (LUA54_FOUND)
        set(LUA_FOUND TRUE)
        set(LUA_INCLUDE_DIRS ${LUA54_INCLUDE_DIRS})
        set(LUA_LIBRARIES ${LUA54_LIBRARIES})
        set(LUA_LIBRARY_DIRS ${LUA54_LIBRARY_DIRS})
    endif ()
    if (NOT LUA_FOUND)
        pkg_check_modules(LUA55 QUIET lua5.5)
        if (LUA55_FOUND)
            set(LUA_FOUND TRUE)
            set(LUA_INCLUDE_DIRS ${LUA55_INCLUDE_DIRS})
            set(LUA_LIBRARIES ${LUA55_LIBRARIES})
            set(LUA_LIBRARY_DIRS ${LUA55_LIBRARY_DIRS})
        endif ()
    endif ()
    if (NOT LUA_FOUND)
        pkg_check_modules(LUAGEN QUIET lua)
        if (LUAGEN_FOUND)
            set(LUA_FOUND TRUE)
            set(LUA_INCLUDE_DIRS ${LUAGEN_INCLUDE_DIRS})
            set(LUA_LIBRARIES ${LUAGEN_LIBRARIES})
            set(LUA_LIBRARY_DIRS ${LUAGEN_LIBRARY_DIRS})
        endif ()
    endif ()
endif ()
if (LUA_FOUND)
    include_directories(${LUA_INCLUDE_DIRS})
    link_directories(${LUA_LIBRARY_DIRS})
    message(STATUS "Found Lua: includes=${LUA_INCLUDE_DIRS}, libs=${LUA_LIBRARIES}, libdirs=${LUA_LIBRARY_DIRS}")
else ()
    # Fallback for systems where Lua is installed from source without pkg-config
    include_directories(/usr/include/lua5.4)
    include_directories(/usr/local/include/lua5.4)
    # macOS Homebrew paths (Lua 5.5 or 5.4)
    if (APPLE)
        include_directories(/opt/homebrew/include/lua)
        include_directories(/opt/homebrew/include/lua5.5)
        include_directories(/opt/homebrew/include/lua5.4)
        include_directories(/usr/local/opt/lua/include)
    endif ()
    set(LUA_LIBRARIES lua)
endif ()

IF (WIN32)
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -Wl,--export-all-symbols")
ELSEIF (APPLE)
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -Wl,-export_dynamic")
ELSE ()
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -Wl,-E")
ENDIF ()

add_executable(unit_tests ${TEST_SRC_LIST})
# 模块开关宏（0/1）：个别测试把可选模块当夹具时用 #if FAKELUA_WITH_X 门控自己。
foreach (_fl_mod NET HTTP URL TIMER RUNTIME EVENT MYSQL REDIS CRYPTO COMPRESS JSON SERIALIZE PROTOBUF CONTAINER YAML XML TOML INI CSV SQLITE PROCESS LOG RANDOM)
    target_compile_definitions(unit_tests PRIVATE FAKELUA_WITH_${_fl_mod}=$<BOOL:${FAKELUA_WITH_${_fl_mod}}>)
endforeach ()
target_compile_definitions(unit_tests PRIVATE FAKELUA_BUILD_SHARED=$<BOOL:${FAKELUA_BUILD_SHARED}>)
# selfhost 差分测试定位仓库根目录（selfhost/*.lua 与 test/lua 语料）。
target_compile_definitions(unit_tests PRIVATE SELFHOST_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/..")
# test_selfhost.cpp 直接 #include <libtcc.h>，使用内嵌 tinycc 导出的头目录，不依赖系统 libtcc-dev。
target_include_directories(unit_tests PRIVATE ${CMAKE_BINARY_DIR}/third_party/tinycc_include)
if (TARGET tinycc_external)
    add_dependencies(unit_tests tinycc_external)
endif ()
# Direct MySQL connection/pool unit tests use their internal dependency headers.
foreach (_fl_test_dependency event_core mariadbclient libmariadb)
    if (TARGET ${_fl_test_dependency})
        target_include_directories(unit_tests PRIVATE $<TARGET_PROPERTY:${_fl_test_dependency},INCLUDE_DIRECTORIES>)
    endif ()
endforeach ()
if (USE_COV)
    target_compile_definitions(unit_tests PRIVATE FAKELUA_TEST_NO_GCC_CACHE=1)
endif ()

# dl is only available on Linux. macOS and Windows don't need it.
if (NOT WIN32 AND NOT APPLE)
    target_link_libraries(unit_tests PRIVATE dl)
endif ()
find_package(Threads REQUIRED)
# test_crypto calls OpenSSL APIs directly; Windows fakelua.dll does not
# re-export them (--exclude-libs,ALL), so unit_tests must link OpenSSL itself.
# 模块关掉时对应目标不存在，按开关挑（与 src 的 TARGET_LIB 同口径）。
set(_fl_test_libs gtest_main ${LUA_LIBRARIES} Threads::Threads)
if (FAKELUA_WITH_CONTAINER)
    list(APPEND _fl_test_libs Boost::container)
endif ()
if (FAKELUA_WITH_COMPRESS)
    list(APPEND _fl_test_libs lz4_static)
endif ()
# FAKELUA_WITH_OPENSSL 是 src/ 作用域派生变量，test/ 看不到，按同一规则从缓存开关重派生：
# OpenSSL 在 crypto/http/libevent 任一开启时需要。
set(_fl_test_with_openssl OFF)
if (FAKELUA_WITH_CRYPTO OR FAKELUA_WITH_HTTP OR FAKELUA_WITH_NET OR FAKELUA_WITH_EVENT OR FAKELUA_WITH_MYSQL OR FAKELUA_WITH_REDIS)
    set(_fl_test_with_openssl ON)
endif ()
if (_fl_test_with_openssl)
    list(APPEND _fl_test_libs OpenSSL::SSL OpenSSL::Crypto)
endif ()
fakelua_link_fakelua(unit_tests)
target_link_libraries(unit_tests PRIVATE ${_fl_test_libs})
if (FAKELUA_DYNAMIC_EXTERNAL_MODULES)
    # 动态模式下外部模块在 libfakelua_*.so 里；部分单测直接调 C++ API，
    # MODULE 不能当普通依赖链接，改链产物路径，并设 RPATH 以便运行/解析。
    target_include_directories(unit_tests PRIVATE ${CMAKE_SOURCE_DIR}/libs)
    set(_fl_ut_plugins
        compress crypto json serialize protobuf container
        yaml xml toml ini csv sqlite process url random log net)
    foreach (_fl_p IN LISTS _fl_ut_plugins)
        if (TARGET fakelua_${_fl_p})
            add_dependencies(unit_tests fakelua_${_fl_p})
            target_link_libraries(unit_tests PRIVATE "$<TARGET_FILE:fakelua_${_fl_p}>")
        endif ()
    endforeach ()
    set_property(TARGET unit_tests APPEND PROPERTY BUILD_RPATH "${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_LIBDIR}")
    set_property(TARGET unit_tests APPEND PROPERTY INSTALL_RPATH "${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_LIBDIR}")
    if (APPLE)
        # @rpath 插件 install_name：再补相对 bin→lib 的路径，避免只靠绝对 BUILD_RPATH。
        set_property(TARGET unit_tests APPEND PROPERTY BUILD_RPATH "@loader_path/../${CMAKE_INSTALL_LIBDIR}")
        set_property(TARGET unit_tests APPEND PROPERTY INSTALL_RPATH "@loader_path/../${CMAKE_INSTALL_LIBDIR}")
        set_target_properties(unit_tests PROPERTIES BUILD_WITH_INSTALL_RPATH TRUE MACOSX_RPATH ON)
    endif ()
endif ()

add_test(NAME unit COMMAND ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_BINDIR}/unit_tests
        WORKING_DIRECTORY ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_BINDIR})

# Stage 3/4：静态构建下打包 + 干净室重建（包内编译器自编译不动点 + 样例行为）。
# 长耗时（两次 AOT 链接），只挂 CTest，CI 的静态矩阵跑 unit_tests 不走这条，
# 专用门禁在 .github/workflows/selfhost.yml。
if (NOT FAKELUA_BUILD_SHARED AND NOT WIN32)
    add_test(NAME selfhost_package_cleanroom
            COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/../selfhost/e2e_check.sh
                    ${CMAKE_BINARY_DIR} ${CMAKE_BINARY_DIR}/selfhost-e2e-work)
    set_tests_properties(selfhost_package_cleanroom PROPERTIES TIMEOUT 1800)
endif ()

add_custom_command(
        TARGET unit_tests
        POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/lua/ ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_BINDIR}/
)

IF (WIN32)
    add_custom_command(
            TARGET unit_tests
            POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_BINARY_DIR}/third_party/tinycc/ ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_BINDIR}/
    )
ENDIF ()
