cmake_minimum_required(VERSION 3.5 FATAL_ERROR)

PROJECT(flua)

#add gflags
CPMAddPackage(
        NAME gflags
        GITHUB_REPOSITORY gflags/gflags
        GIT_TAG v2.2.2
        EXCLUDE_FROM_ALL YES
        OPTIONS
        "BUILD_SHARED_LIBS OFF"
        "INSTALL_HEADERS OFF"
        "INSTALL_SHARED_LIBS OFF"
        "INSTALL_STATIC_LIBS OFF"
        "REGISTER_INSTALL_PREFIX OFF"
        "BUILD_TESTING OFF"
)

aux_source_directory(./ LUA_SRC_LIST)
include_directories(./)
include_directories(../include)

IF (WIN32)
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -Wl,--export-all-symbols")
ELSEIF (APPLE)
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -Wl,-export_dynamic")
ELSE ()
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -Wl,-E")
ENDIF ()

add_executable(flua ${LUA_SRC_LIST})

fakelua_link_fakelua(flua)
target_link_libraries(flua PRIVATE gflags::gflags)

set_target_properties(flua PROPERTIES
    INSTALL_RPATH "${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_LIBDIR}"
)

# flua 单独一个 component，并且标 OPTIONAL：只构建库（cmake --build . --target fakelua）
# 再执行安装时，缺少的可执行文件会被跳过而不是让安装整体失败。
install(TARGETS flua
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    COMPONENT cli
    OPTIONAL
)
