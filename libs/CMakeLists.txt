# 外部原生模块：与 test/ 同级。每个目录一个模块，编成 libfakelua_<组>.so。
# 源码清单、三方依赖和模块开关由 src/CMakeLists.txt 收集后交给父作用域。
cmake_minimum_required(VERSION 3.5 FATAL_ERROR)
enable_language(C)
find_package(Threads REQUIRED)

# OpenSSL / MariaDB 的传递依赖里是系统非 PIC 的 libz.a，链进 .so 会失败。
# 换成本仓库 PIC 的 zlibstatic。
function (fakelua_swap_system_zlib _target)
    if (NOT TARGET ${_target} OR NOT TARGET zlibstatic)
        return()
    endif ()
    foreach (_prop LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
        get_target_property(_libs ${_target} ${_prop})
        if (NOT _libs)
            continue()
        endif ()
        set(_out "")
        foreach (_e IN LISTS _libs)
            if (_e MATCHES "/libz\\.a$")
                list(APPEND _out zlibstatic)
            else ()
                list(APPEND _out "${_e}")
            endif ()
        endforeach ()
        set_property(TARGET ${_target} PROPERTY ${_prop} "${_out}")
    endforeach ()
endfunction ()
foreach (_fl_zhost mariadbclient libmariadb OpenSSL::Crypto OpenSSL::SSL event_openssl event_core event_extra)
    fakelua_swap_system_zlib(${_fl_zhost})
endforeach ()

# ── 外部模块插件（动态模式）──
# 每个插件是一个 MODULE 库，导出 extern "C" 注册入口 fakelua_register_<模块>；
# 入口源文件在配置期生成（generated_ext/register_<组>.cpp）。net/http/event/
# mysql/redis/runtime/timer 互相调用（runtime.tick 驱动各模块 TickAll、共用
# IoContext），故合成一个 fakelua_net；其余模块各自成库。插件只链接自己的
# 三方依赖；核心符号：共享核心下链 libfakelua，静态核心下由宿主 exe 的
# 导出动态符号满足（flua/测试/AOT 程序均带 -E/-export_dynamic）。插件永不 dlclose。
set(FAKELUA_EXT_REG_MAP
    "NET:net:RegisterNetLibraryApi"
    "HTTP:http:RegisterHttpLibraryApi"
    "URL:url:RegisterUrlLibraryApi"
    "REDIS:redis:RegisterRedisLibraryApi"
    "PROCESS:process:RegisterProcessLibraryApi"
    "TIMER:timer:RegisterTimerLibraryApi"
    "RUNTIME:runtime:RegisterRuntimeLibraryApi"
    "SERIALIZE:serialize:RegisterSerializeLibraryApi"
    "PROTOBUF:protobuf:RegisterProtobufLibraryApi"
    "CRYPTO:crypto:RegisterCryptoLibraryApi"
    "MYSQL:mysql:RegisterMysqlLibraryApi,RegisterMysqlPoolApi"
    "COMPRESS:compress:RegisterCompressLibraryApi"
    "JSON:json:RegisterJsonLibraryApi"
    "CSV:csv:RegisterCsvLibraryApi"
    "SQLITE:sqlite:RegisterSqliteLibraryApi"
    "EVENT:event:RegisterEventLibraryApi"
    "RANDOM:random:RegisterRandomLibraryApi"
    "CONTAINER:container:RegisterContainerLibraryApi"
    "YAML:yaml:RegisterYamlLibraryApi"
    "XML:xml:RegisterXmlLibraryApi"
    "TOML:toml:RegisterTomlLibraryApi"
    "INI:ini:RegisterIniLibraryApi"
    "LOG:log:RegisterLogLibraryApi")
set(_fl_net_group_mods NET HTTP EVENT MYSQL REDIS RUNTIME TIMER)
file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/generated_ext)
if (FAKELUA_DYNAMIC_EXTERNAL_MODULES)
    set(_fl_ext_inc "")
    set(_fl_plugin_groups "")
    foreach (_fl_mod IN LISTS FAKELUA_EXT_MODULE_LIST)
        if (NOT FAKELUA_WITH_${_fl_mod})
            continue()
        endif ()
        string(TOLOWER ${_fl_mod} _fl_lower)
        list(FIND _fl_net_group_mods ${_fl_mod} _fl_net_pos)
        if (NOT _fl_net_pos EQUAL -1)
            set(_fl_plug_group net)
        else ()
            set(_fl_plug_group ${_fl_lower})
        endif ()
        set(_fl_libfile "${CMAKE_SHARED_MODULE_PREFIX}fakelua_${_fl_plug_group}${CMAKE_SHARED_MODULE_SUFFIX}")
        string(APPEND _fl_ext_inc "{\"${_fl_lower}\", \"${_fl_libfile}\", \"fakelua_register_${_fl_lower}\"},\n")
        list(FIND _fl_plugin_groups ${_fl_plug_group} _fl_grp_pos)
        if (_fl_grp_pos EQUAL -1)
            list(APPEND _fl_plugin_groups ${_fl_plug_group})
        endif ()
    endforeach ()
    foreach (_fl_plug_group IN LISTS _fl_plugin_groups)
        set(_fl_srcs "")
        set(_fl_group_deps "")
        set(_fl_group_mods "")
        set(_fl_gen "#include \"state/state.h\"\n")
        string(APPEND _fl_gen "#if defined(_WIN32)\n#define FAKELUA_EXT_EXPORT __declspec(dllexport)\n#else\n#define FAKELUA_EXT_EXPORT __attribute__((visibility(\"default\")))\n#endif\n")
        foreach (_fl_mod IN LISTS FAKELUA_EXT_MODULE_LIST)
            if (NOT FAKELUA_WITH_${_fl_mod})
                continue()
            endif ()
            string(TOLOWER ${_fl_mod} _fl_lower)
            list(FIND _fl_net_group_mods ${_fl_mod} _fl_net_pos)
            if (NOT _fl_net_pos EQUAL -1)
                set(_fl_this_group net)
            else ()
                set(_fl_this_group ${_fl_lower})
            endif ()
            if (NOT _fl_this_group STREQUAL _fl_plug_group)
                continue()
            endif ()
            list(APPEND _fl_group_mods ${_fl_mod})
            list(APPEND _fl_srcs ${FAKELUA_EXT_SRC_${_fl_mod}})
            list(APPEND _fl_group_deps ${FAKELUA_EXT_DEPS_${_fl_mod}})
            # 注册表里找本模块的命名空间与注册函数（mysql 有两个）。
            set(_fl_ns "")
            set(_fl_funcs "")
            foreach (_fl_entry IN LISTS FAKELUA_EXT_REG_MAP)
                string(FIND "${_fl_entry}" "${_fl_mod}:" _fl_pos)
                if (_fl_pos EQUAL 0)
                    string(REPLACE ":" ";" _fl_parts "${_fl_entry}")
                    list(GET _fl_parts 1 _fl_ns)
                    list(GET _fl_parts 2 _fl_funcs_raw)
                    break()
                endif ()
            endforeach ()
            string(REPLACE "," ";" _fl_funcs "${_fl_funcs_raw}")
            string(APPEND _fl_gen "#include \"${_fl_lower}/native_${_fl_lower}.h\"\n")
            string(APPEND _fl_gen "extern \"C\" FAKELUA_EXT_EXPORT void fakelua_register_${_fl_lower}(fakelua::State *s) {\n")
            foreach (_fl_func IN LISTS _fl_funcs)
                string(STRIP "${_fl_func}" _fl_func)
                if (_fl_func)
                    string(APPEND _fl_gen "    fakelua::${_fl_ns}::${_fl_func}(s);\n")
                endif ()
            endforeach ()
            string(APPEND _fl_gen "}\n")
        endforeach ()
        if (_fl_plug_group STREQUAL "net")
            # IoContext 的真实实现只在 net 插件里（libevent 分支）；核心里是同布局的桩。
            list(APPEND _fl_srcs ${CMAKE_SOURCE_DIR}/src/native/native_io_context.cpp)
            string(APPEND _fl_gen "#include \"native/native_io_context.h\"\n")
            string(APPEND _fl_gen "extern \"C\" FAKELUA_EXT_EXPORT void fakelua_plugin_init(fakelua::State *s) {\n#if defined(FAKELUA_WITH_LIBEVENT)\n    fakelua::native::InitPluginIoContext(s);\n#endif\n}\n")
            set(_fl_cleanup_calls "")
            if (FAKELUA_WITH_NET)
                string(APPEND _fl_cleanup_calls "    fakelua::net::OnStateDeleted(s);\n")
            endif ()
            if (FAKELUA_WITH_HTTP)
                string(APPEND _fl_cleanup_calls "    fakelua::http::OnStateDeleted(s);\n")
            endif ()
            if (FAKELUA_WITH_REDIS)
                string(APPEND _fl_cleanup_calls "    fakelua::redis::OnStateDeleted(s);\n")
            endif ()
            if (FAKELUA_WITH_MYSQL)
                string(APPEND _fl_cleanup_calls "    fakelua::mysql::OnStateDeleted(s);\n")
            endif ()
            if (_fl_cleanup_calls)
                string(APPEND _fl_gen "extern \"C\" FAKELUA_EXT_EXPORT void fakelua_on_state_deleted(fakelua::State *s) {\n${_fl_cleanup_calls}}\n")
            endif ()
        endif ()
        if (_fl_plug_group STREQUAL "sqlite")
            list(APPEND _fl_srcs ${FAKELUA_EXT_SRC_SQLITE_AMALG})
            string(APPEND _fl_gen "extern \"C\" FAKELUA_EXT_EXPORT void fakelua_on_state_deleted(fakelua::State *s) {\n    fakelua::sqlite::OnStateDeleted(s);\n}\n")
        endif ()
        if (_fl_plug_group STREQUAL "ini")
            list(APPEND _fl_srcs ${FAKELUA_EXT_SRC_INI_C})
        endif ()
        file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/generated_ext/register_${_fl_plug_group}.cpp "${_fl_gen}")
        add_library(fakelua_${_fl_plug_group} MODULE ${_fl_srcs} ${CMAKE_CURRENT_BINARY_DIR}/generated_ext/register_${_fl_plug_group}.cpp)
        target_include_directories(fakelua_${_fl_plug_group} PRIVATE
            ${CMAKE_SOURCE_DIR}/src
            ${CMAKE_SOURCE_DIR}/src/platform
            ${CMAKE_SOURCE_DIR}/include
            ${CMAKE_SOURCE_DIR}/libs
            ${CMAKE_BINARY_DIR}/generated
            ${FAKELUA_BUILD_INCLUDE_DIRS})
        # 系统静态 libz 非 PIC，插件里一律用 zlibstatic。
        if (TARGET zlibstatic)
            target_link_libraries(fakelua_${_fl_plug_group} PRIVATE zlibstatic)
        endif ()
        foreach (_fl_mod IN LISTS _fl_group_mods)
            target_compile_definitions(fakelua_${_fl_plug_group} PRIVATE FAKELUA_WITH_${_fl_mod}=1)
        endforeach ()
        set(_fl_need_boost OFF)
        if (FAKELUA_WITH_BOOST)
            foreach (_fl_bmod URL JSON CONTAINER CRYPTO SERIALIZE PROCESS)
                list(FIND _fl_group_mods ${_fl_bmod} _fl_bpos)
                if (NOT _fl_bpos EQUAL -1)
                    set(_fl_need_boost ON)
                endif ()
            endforeach ()
            if (_fl_plug_group STREQUAL "net")
                list(FIND _fl_group_mods HTTP _fl_bpos)
                if (NOT _fl_bpos EQUAL -1)
                    set(_fl_need_boost ON)
                endif ()
            endif ()
        endif ()
        if (_fl_need_boost)
            target_compile_definitions(fakelua_${_fl_plug_group} PRIVATE FAKELUA_WITH_BOOST=1)
            target_include_directories(fakelua_${_fl_plug_group} PRIVATE ${FAKELUA_BOOST_INCLUDE_DIRS})
        endif ()
        if (_fl_plug_group STREQUAL "net")
            if (FAKELUA_WITH_LIBEVENT)
                target_compile_definitions(fakelua_${_fl_plug_group} PRIVATE FAKELUA_WITH_LIBEVENT=1)
            endif ()
            if (FAKELUA_WITH_OPENSSL)
                target_compile_definitions(fakelua_${_fl_plug_group} PRIVATE FAKELUA_WITH_OPENSSL=1)
            endif ()
        endif ()
        if (_fl_plug_group STREQUAL "crypto" AND FAKELUA_WITH_OPENSSL)
            target_compile_definitions(fakelua_${_fl_plug_group} PRIVATE FAKELUA_WITH_OPENSSL=1)
        endif ()
        target_link_libraries(fakelua_${_fl_plug_group} PRIVATE ${_fl_group_deps})
        target_link_libraries(fakelua_${_fl_plug_group} PRIVATE Threads::Threads)
        if (FAKELUA_BUILD_SHARED)
            target_link_libraries(fakelua_${_fl_plug_group} PRIVATE fakelua)
        elseif (APPLE)
            target_link_options(fakelua_${_fl_plug_group} PRIVATE -undefined dynamic_lookup)
        endif ()
        set_target_properties(fakelua_${_fl_plug_group} PROPERTIES
            OUTPUT_NAME fakelua_${_fl_plug_group}
            CXX_VISIBILITY_PRESET hidden
            VISIBILITY_INLINES_HIDDEN ON
            LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_LIBDIR}")
        install(TARGETS fakelua_${_fl_plug_group}
            LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
            RUNTIME DESTINATION ${CMAKE_INSTALL_LIBDIR})
    endforeach ()
else ()
    set(_fl_ext_inc "{\"\", \"\", \"\"},\n")
endif ()
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/generated_ext/external_modules.inc "${_fl_ext_inc}")
if (TARGET fakelua)
    target_include_directories(fakelua PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated_ext)
endif ()

