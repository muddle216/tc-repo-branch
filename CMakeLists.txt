cmake_minimum_required(VERSION 3.15)
cmake_policy(SET CMP0091 NEW)   # let MSVC_RUNTIME_LIBRARY work (static CRT)

project(TCRepoBranch CXX)

if(NOT DEFINED PLUGIN_SUFFIX)
    set(PLUGIN_SUFFIX ".wdx")
endif()

add_library(TCRepoBranch SHARED
    src/TCRepoBranch.cpp
    TCRepoBranch.def
    version.rc
)

target_include_directories(TCRepoBranch PRIVATE include)

set_target_properties(TCRepoBranch PROPERTIES
    OUTPUT_NAME "TCRepoBranch"
    PREFIX ""
    SUFFIX "${PLUGIN_SUFFIX}"
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
)

target_compile_definitions(TCRepoBranch PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)

if(MSVC)
    target_compile_options(TCRepoBranch PRIVATE /utf-8 /W3 /EHsc)
    target_compile_options(TCRepoBranch PRIVATE $<$<CONFIG:Release>:/O2>)
endif()

option(BUILD_PROBE "Build the standalone probe used to check the plugin outside Total Commander" OFF)
if(BUILD_PROBE)
    add_executable(wdxprobe tools/wdx_probe.cpp)
    target_compile_definitions(wdxprobe PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
    if(MSVC)
        target_compile_options(wdxprobe PRIVATE /utf-8 /W3)
    endif()
endif()
