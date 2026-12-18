cmake_minimum_required(VERSION 3.25)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)

if ("${CMAKE_SYSTEM_NAME}" STREQUAL "iOS" OR IOS)
    set(CMAKE_OSX_ARCHITECTURES "arm64")
else()
    set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64")
endif()

project(EditorMCP VERSION 1.0.0 LANGUAGES CXX C)

# Enable Arc networking & timer modules BEFORE adding Geode SDK
set(ARC_FEATURE_NET ON CACHE BOOL "Enable Arc networking for Editor MCP HTTP server" FORCE)
set(ARC_FEATURE_TIME ON CACHE BOOL "Enable Arc timers for Editor MCP" FORCE)

if (NOT DEFINED ENV{GEODE_SDK})
    message(FATAL_ERROR "Unable to find Geode SDK! Please define GEODE_SDK environment variable to point to Geode")
else()
    message(STATUS "Found Geode: $ENV{GEODE_SDK}")
endif()

add_subdirectory($ENV{GEODE_SDK} ${CMAKE_CURRENT_BINARY_DIR}/geode)

# Fetch official Lua 5.4.8 source via CPM and build as a static C99 library
CPMAddPackage(
    NAME lua
    GITHUB_REPOSITORY "lua/lua"
    GIT_TAG "v5.4.8"
    DOWNLOAD_ONLY YES
)

file(GLOB LUA_CORE_SOURCES CONFIGURE_DEPENDS "${lua_SOURCE_DIR}/*.c")
list(FILTER LUA_CORE_SOURCES EXCLUDE REGEX ".*/(lua|luac|onelua|ltests)\\.c$")

add_library(lua54 STATIC ${LUA_CORE_SOURCES})
target_include_directories(lua54 PUBLIC "${lua_SOURCE_DIR}")
if (MSVC OR CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    target_compile_options(lua54 PRIVATE
        $<$<C_COMPILER_ID:Clang>:-Wno-everything>
        $<$<C_COMPILER_ID:MSVC>:/W0>
    )
endif()

set(EDITOR_MCP_CORE_SOURCES
    src/editor/GDObjectCodec.cpp
    src/editor/PngEncoder.cpp
    src/server/HttpCodec.cpp
    src/scripting/LuaEngine.cpp
)

# Main Geode Mod shared library
add_library(${PROJECT_NAME} SHARED
    ${EDITOR_MCP_CORE_SOURCES}
    src/main.cpp
    src/core/ActivityLog.cpp
    src/server/ToolRegistry.cpp
    src/server/McpServer.cpp
    src/editor/ObjectRegistry.cpp
    src/editor/EditorEngine.cpp
    src/scripting/PrefabManager.cpp
    src/ui/EditorHudHook.cpp
    src/ui/McpControlPopup.cpp
)

target_include_directories(${PROJECT_NAME} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(${PROJECT_NAME} lua54)

setup_geode_mod(${PROJECT_NAME})

# Optional standalone C++ unit test executable (static matjson + Lua 5.4 + zero GD runtime dependency)
option(EDITOR_MCP_BUILD_TESTS "Build standalone C++ unit tests for Editor MCP core modules" OFF)
if (EDITOR_MCP_BUILD_TESTS)
    CPMAddPackage("gh:geode-sdk/ordered-map#d4d347edfd26c50b9429522c9f112186d01a8698")
    CPMAddPackage("gh:fastfloat/fast_float@8.3.2")

    get_target_property(_MATJSON_INCLUDES mat-json INTERFACE_INCLUDE_DIRECTORIES)
    list(GET _MATJSON_INCLUDES 0 _MATJSON_INC_FIRST)
    get_filename_component(_MATJSON_ROOT "${_MATJSON_INC_FIRST}/.." ABSOLUTE)
    add_executable(editor_mcp_tests
        tests/test_core.cpp
        ${EDITOR_MCP_CORE_SOURCES}
        "${_MATJSON_ROOT}/src/dump.cpp"
        "${_MATJSON_ROOT}/src/impl.cpp"
        "${_MATJSON_ROOT}/src/iterator.cpp"
        "${_MATJSON_ROOT}/src/parser.cpp"
        "${_MATJSON_ROOT}/src/value.cpp"
        "${_MATJSON_ROOT}/src/external/zmij.cc"
    )
    target_include_directories(editor_mcp_tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
        "${_MATJSON_ROOT}/include"
        "${_MATJSON_ROOT}/src"
    )
    target_link_libraries(editor_mcp_tests PRIVATE lua54 fmt::fmt GeodeResult tsl::ordered_map fast_float)
endif()
