cmake_minimum_required(VERSION 3.20)
project(RTShell CXX C)

# x64 (build.cmd) or x86 (build-x86.cmd), each with its own rva map
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(RTSHELL_ARCH x64)
    set(RTSHELL_RVAMAP ${CMAKE_CURRENT_SOURCE_DIR}/dll/rvamap.txt)
elseif(CMAKE_SIZEOF_VOID_P EQUAL 4)
    set(RTSHELL_ARCH x86)
    set(RTSHELL_RVAMAP ${CMAKE_CURRENT_SOURCE_DIR}/dll/rvamap-x86.txt)
    # x86 build, the .rc picks rvamap-x86.txt
    add_compile_definitions(RTSHELL_X86=1)
else()
    message(FATAL_ERROR "Unsupported pointer size ${CMAKE_SIZEOF_VOID_P}")
endif()
message(STATUS "RTShell: building ${RTSHELL_ARCH}, RVA map ${RTSHELL_RVAMAP}")

# version comes from version.txt (just "2.1" or so), everything else picks it up from rtshell_version.h
file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/version.txt RTSHELL_VERSION LIMIT_COUNT 1 ENCODING UTF-8)
string(STRIP "${RTSHELL_VERSION}" RTSHELL_VERSION)
if(NOT RTSHELL_VERSION MATCHES "^([0-9]+)(\\.([0-9]+))?(\\.([0-9]+))?$")
    message(FATAL_ERROR "version.txt should look like 2.1, got '${RTSHELL_VERSION}'")
endif()
set(RTSHELL_VER_MAJOR ${CMAKE_MATCH_1})
set(RTSHELL_VER_MINOR 0)
set(RTSHELL_VER_PATCH 0)
if(CMAKE_MATCH_3)
    set(RTSHELL_VER_MINOR ${CMAKE_MATCH_3})
endif()
if(CMAKE_MATCH_5)
    set(RTSHELL_VER_PATCH ${CMAKE_MATCH_5})
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/version.txt)
file(CONFIGURE OUTPUT ${CMAKE_BINARY_DIR}/generated/rtshell_version.h CONTENT [=[
#ifndef RTSHELL_VERSION_H
#define RTSHELL_VERSION_H
#define RTSHELL_VERSION_STR "@RTSHELL_VERSION@"
#define RTSHELL_VERSION_WSTR L"@RTSHELL_VERSION@"
#define RTSHELL_VER_MAJOR @RTSHELL_VER_MAJOR@
#define RTSHELL_VER_MINOR @RTSHELL_VER_MINOR@
#define RTSHELL_VER_PATCH @RTSHELL_VER_PATCH@
#endif
]=] @ONLY)
include_directories(${CMAKE_BINARY_DIR}/generated)
message(STATUS "RTShell: version ${RTSHELL_VERSION}")

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(MSVC)
    add_compile_options(/W3 /permissive- /Zc:__cplusplus /utf-8)
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
    # TCHAR macros -> W
    add_compile_definitions(UNICODE _UNICODE)
    # 8.1, static crt
    add_compile_definitions(_WIN32_WINNT=0x0603 WINVER=0x0603)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

include(FetchContent)
# minhook source only, its cmake wants 2.8.12 which cmake 4 refuses, so we build it ourselves
# DOWNLOAD_EXTRACT_TIMESTAMP is 3.24+, vs2019's cmake 3.20 eats it as part of URL and dies, so only pass it when it's known
set(RTSHELL_MINHOOK_EXTRA)
if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.24)
    set(RTSHELL_MINHOOK_EXTRA DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
endif()
FetchContent_Declare(
    minhook
    URL https://github.com/TsudaKageyu/minhook/archive/refs/tags/v1.3.3.zip
    ${RTSHELL_MINHOOK_EXTRA}
    SOURCE_SUBDIR do-not-configure
)
FetchContent_MakeAvailable(minhook)

add_library(minhook STATIC
    ${minhook_SOURCE_DIR}/src/buffer.c
    ${minhook_SOURCE_DIR}/src/hook.c
    ${minhook_SOURCE_DIR}/src/trampoline.c
    ${minhook_SOURCE_DIR}/src/hde/hde32.c
    ${minhook_SOURCE_DIR}/src/hde/hde64.c
)
target_include_directories(minhook PUBLIC ${minhook_SOURCE_DIR}/include)

# shared code
add_library(rtcommon STATIC
    common/rt_common.cpp
    sig/sig.cpp
    sig/patterns.cpp
)
target_include_directories(rtcommon PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(rtcommon PUBLIC version shlwapi advapi32 shell32)

# injected dll
add_library(rtshell_hook SHARED
    common/rt_payload.cpp
    dll/dllmain.cpp
    dll/feature_startmenu.cpp
    dll/feature_search.cpp
    dll/feature_round_usertile.cpp
    dll/feature_rtmenubacknotify.cpp
    dll/feature_autocoloring.cpp
    dll/feature_taskbarmenuprophook.cpp
    dll/feature_defaultlayout.cpp
    dll/feature_menustore.cpp
    dll/feature_menuverbs.cpp
    dll/feature_startpin.cpp
    dll/feature_tileinput.cpp
    dll/feature_tiledrop.cpp
    dll/rtshell_hook.rc
)
target_link_libraries(rtshell_hook PRIVATE rtcommon minhook
    uxtheme dwmapi shlwapi comctl32 gdi32 user32 ole32 oleaut32 shell32)
target_include_directories(rtshell_hook PRIVATE ${minhook_SOURCE_DIR}/include)
set_target_properties(rtshell_hook PROPERTIES OUTPUT_NAME "rtshell_hook")
# rebuild the .rc when the rva map / menu layout changes
set_source_files_properties(dll/rtshell_hook.rc PROPERTIES
    OBJECT_DEPENDS "${RTSHELL_RVAMAP}")

# agent / injector
add_executable(rtshell WIN32
    host/rtshell.cpp
    host/rtshell.rc
)
target_link_libraries(rtshell PRIVATE rtcommon advapi32 shlwapi user32 shell32)

# setup wizard
add_executable(rtshell-setup WIN32
    setup/wizard.cpp
    setup/extract.cpp
    setup/install.cpp
    setup/options.cpp
    setup/prereq.cpp
    setup/setup.rc
)
target_link_libraries(rtshell-setup PRIVATE rtcommon comctl32 comdlg32 shlwapi user32 gdi32 ole32 oleaut32 wbemuuid shell32 virtdisk setupapi windowscodecs)
# helper scripts next to the exes
add_custom_command(TARGET rtshell-setup POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${CMAKE_CURRENT_SOURCE_DIR}/scripts/rtshell-logging-on.reg
            ${CMAKE_CURRENT_SOURCE_DIR}/scripts/rtshell-logging-off.reg
            ${CMAKE_CURRENT_SOURCE_DIR}/scripts/rtshell-notification-off.reg
            ${CMAKE_CURRENT_SOURCE_DIR}/scripts/rtshell-notification-on.reg
            $<TARGET_FILE_DIR:rtshell-setup>
    COMMENT "Copying the logging and notification .reg files to the output folder")

# installer stub, wizard glues the payload onto a copy
add_executable(rtshell-installer-stub WIN32
    setup/stub.cpp
    setup/install.cpp
    setup/options.cpp
    setup/prereq.cpp
    setup/stub.rc
)
target_link_libraries(rtshell-installer-stub PRIVATE rtcommon comctl32 shlwapi user32 gdi32 ole32 oleaut32 wbemuuid shell32)

# dev tool, pdb -> rva map
add_executable(rtshell-sigtool tools/sigtool.cpp tools/sigtool.rc)
target_link_libraries(rtshell-sigtool PRIVATE rtcommon dbghelp)

# wWinMain / wmain entry points
if(MSVC)
    target_link_options(rtshell               PRIVATE /ENTRY:wWinMainCRTStartup)
    target_link_options(rtshell-setup         PRIVATE /ENTRY:wWinMainCRTStartup)
    target_link_options(rtshell-installer-stub PRIVATE /ENTRY:wWinMainCRTStartup)
    target_link_options(rtshell-sigtool       PRIVATE /ENTRY:wmainCRTStartup)

    # manifest comes from the .rc, no second one (CVT1100)
    target_link_options(rtshell               PRIVATE /MANIFEST:NO)
    target_link_options(rtshell-setup         PRIVATE /MANIFEST:NO)
    target_link_options(rtshell-installer-stub PRIVATE /MANIFEST:NO)
endif()
