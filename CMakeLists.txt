cmake_minimum_required(VERSION 3.25)

project(xanadu-browser
    VERSION 0.2.0
    LANGUAGES CXX C
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(XANADU_BUILD_TESTS "Build doctest unit test suites" ON)
option(XANADU_BUILD_UI "Build SDL3 + Dear ImGui desktop browser executable" ON)

include(cmake/XanaduTargets.cmake)
include(FetchContent)

# ---------------------------------------------------------------------------
# Test framework (doctest via FetchContent, offline-safe fixtures)
# ---------------------------------------------------------------------------
if(XANADU_BUILD_TESTS)
    include(CTest)
    set(DOCTEST_WITH_TESTS OFF CACHE BOOL "" FORCE)
    set(DOCTEST_WITH_MAIN_IN_STATIC_LIB OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(
        doctest
        GIT_REPOSITORY https://github.com/doctest/doctest.git
        GIT_TAG        v2.5.3
        GIT_SHALLOW    TRUE
    )
    FetchContent_MakeAvailable(doctest)
endif()

# ---------------------------------------------------------------------------
# Headless third-party dependencies (vcpkg or system/FetchContent fallback)
# Note: SDL3 and Dear ImGui are isolated strictly inside apps/desktop/CMakeLists.txt.
# ---------------------------------------------------------------------------
find_package(CURL REQUIRED)
find_package(Threads REQUIRED)

find_package(unofficial-sqlite3 CONFIG QUIET)
if(TARGET unofficial::sqlite3::sqlite3)
    set(XANADU_SQLITE3_TARGET unofficial::sqlite3::sqlite3)
else()
    find_package(SQLite3 REQUIRED)
    set(XANADU_SQLITE3_TARGET SQLite::SQLite3)
endif()

find_package(lexbor CONFIG QUIET)
if(TARGET lexbor::lexbor)
    set(XANADU_LEXBOR_TARGET lexbor::lexbor)
elseif(TARGET lexbor::lexbor_static)
    set(XANADU_LEXBOR_TARGET lexbor::lexbor_static)
else()
    set(LEXBOR_BUILD_SHARED OFF CACHE BOOL "" FORCE)
    set(LEXBOR_BUILD_STATIC ON CACHE BOOL "" FORCE)
    set(LEXBOR_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(LEXBOR_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(LEXBOR_INSTALL_HEADERS OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(
        lexbor
        GIT_REPOSITORY https://github.com/lexbor/lexbor.git
        GIT_TAG        v3.0.1
        GIT_SHALLOW    TRUE
    )
    FetchContent_MakeAvailable(lexbor)
    set(XANADU_LEXBOR_TARGET lexbor_static)
endif()

# ---------------------------------------------------------------------------
# Modular Headless Libraries (strict upward DAG order)
# ---------------------------------------------------------------------------
add_subdirectory(libs/foundation) # Rank 10
if(XANADU_BUILD_TESTS)
    add_subdirectory(tests/support)
endif()
add_subdirectory(libs/core)       # Rank 20
add_subdirectory(libs/privacy)    # Rank 25
add_subdirectory(libs/net)        # Rank 30
add_subdirectory(libs/search)     # Rank 35
add_subdirectory(libs/media)      # Rank 35
add_subdirectory(libs/versioning) # Rank 35
add_subdirectory(libs/graph)      # Rank 35
add_subdirectory(libs/exporter)   # Rank 35
add_subdirectory(libs/protocols)  # Rank 40
add_subdirectory(libs/layout)     # Rank 40
add_subdirectory(libs/js)         # Rank 45
add_subdirectory(libs/ext)        # Rank 50
add_subdirectory(libs/mcp)        # Rank 55
add_subdirectory(libs/engine)     # Rank 60

# ---------------------------------------------------------------------------
# Applications
# ---------------------------------------------------------------------------
add_subdirectory(apps/cli)
if(XANADU_BUILD_UI)
    add_subdirectory(apps/desktop)
endif()
