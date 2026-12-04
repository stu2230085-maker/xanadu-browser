cmake_minimum_required(VERSION 3.25)

project(xanadu-browser
    VERSION 0.1.0
    LANGUAGES CXX C
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(XANADU_BUILD_TESTS "Build doctest unit test suites" ON)

# Shared compiler warning and UTF-8 configuration (no third-party headers leaked)
add_library(xanadu_compiler_flags INTERFACE)
target_compile_features(xanadu_compiler_flags INTERFACE cxx_std_20)
if(MSVC)
    target_compile_options(xanadu_compiler_flags INTERFACE
        /utf-8
        /Zc:__cplusplus
        /permissive-
        /W4
    )
    target_compile_definitions(xanadu_compiler_flags INTERFACE
        NOMINMAX
        WIN32_LEAN_AND_MEAN
        _CRT_SECURE_NO_WARNINGS
    )
else()
    target_compile_options(xanadu_compiler_flags INTERFACE
        -Wall
        -Wextra
        -Wpedantic
        -Wconversion
        -Wsign-conversion
    )
endif()

# Layer 1, 2, 3 dependencies (vcpkg or system/FetchContent fallback)
include(FetchContent)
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
# Layer 1: src/net/ (Headless network layer - zero SDL3 / ImGui dependencies)
# ---------------------------------------------------------------------------
add_library(xanadu_net STATIC
    src/net/uri.cpp
    src/net/fetcher.cpp
    src/net/async_fetch_pool.cpp
)
target_include_directories(xanadu_net PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(xanadu_net
    PUBLIC
        xanadu_compiler_flags
        Threads::Threads
    PRIVATE
        CURL::libcurl
)

# ---------------------------------------------------------------------------
# Layer 2: src/core/ (Headless Xanadu Core & SQLite3 LinkStore)
# ---------------------------------------------------------------------------
add_library(xanadu_core STATIC
    src/core/utf8.cpp
    src/core/buffer_store.cpp
    src/core/piece_table.cpp
    src/core/annotation.cpp
    src/core/document.cpp
    src/core/link_store.cpp
)
target_include_directories(xanadu_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(xanadu_core
    PUBLIC
        xanadu_compiler_flags
    PRIVATE
        ${XANADU_SQLITE3_TARGET}
)

# ---------------------------------------------------------------------------
# Layer 3: src/ingest/ (Headless HTML5 [lexbor] + Gopher RFC 1436 normalizer)
# ---------------------------------------------------------------------------
add_library(xanadu_ingest STATIC
    src/ingest/encoding_normalizer.cpp
    src/ingest/html_ingest.cpp
    src/ingest/gopher_ingest.cpp
    src/ingest/ingest_router.cpp
)
target_include_directories(xanadu_ingest PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(xanadu_ingest
    PUBLIC
        xanadu_core
        xanadu_net
        xanadu_compiler_flags
    PRIVATE
        ${XANADU_LEXBOR_TARGET}
)

# ---------------------------------------------------------------------------
# Layer 4: src/js/ (Sandboxed QuickJS-ng v0.18.0+ - zero OS libc / zero UI)
# ---------------------------------------------------------------------------
set(QJS_BUILD_LIBC OFF CACHE BOOL "" FORCE)
set(QJS_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
set(QJS_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(QJS_BUILD_WERROR OFF CACHE BOOL "" FORCE)
set(_XANADU_SAVED_BUILD_SHARED_LIBS ${BUILD_SHARED_LIBS})
set(BUILD_SHARED_LIBS OFF)
FetchContent_Declare(
    quickjs_ng
    GIT_REPOSITORY https://github.com/quickjs-ng/quickjs.git
    GIT_TAG        v0.18.0
    GIT_SHALLOW    TRUE
    EXCLUDE_FROM_ALL
)
FetchContent_MakeAvailable(quickjs_ng)
set(BUILD_SHARED_LIBS ${_XANADU_SAVED_BUILD_SHARED_LIBS})

add_library(xanadu_js STATIC
    src/js/js_runtime.cpp
    src/js/dom_proxy.cpp
    src/js/xanadu_api.cpp
)
target_include_directories(xanadu_js PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(xanadu_js
    PUBLIC
        xanadu_core
        xanadu_compiler_flags
    PRIVATE
        qjs
)

# ---------------------------------------------------------------------------
# Layer 5: src/layout/ (Headless block/inline layout & bridge geometry - zero SDL3/ImGui)
# ---------------------------------------------------------------------------
add_library(xanadu_layout STATIC
    src/layout/line_breaker.cpp
    src/layout/layout_engine.cpp
    src/layout/bridge_geometry.cpp
)
target_include_directories(xanadu_layout PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(xanadu_layout
    PUBLIC
        xanadu_core
        xanadu_compiler_flags
)

# ---------------------------------------------------------------------------
# Layer 6: src/ui/ (SDL3 + Dear ImGui v1.93.1-docking Desktop Browser Shell)
# ---------------------------------------------------------------------------
option(XANADU_BUILD_UI "Build SDL3 + Dear ImGui desktop browser executable" ON)

if(XANADU_BUILD_UI)
    find_package(SDL3 CONFIG QUIET)
    if(NOT TARGET SDL3::SDL3)
        set(SDL_SHARED OFF CACHE BOOL "" FORCE)
        set(SDL_STATIC ON CACHE BOOL "" FORCE)
        set(SDL_TESTS OFF CACHE BOOL "" FORCE)
        set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
        set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
        FetchContent_Declare(
            SDL3
            GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
            GIT_TAG        release-3.2.10
            GIT_SHALLOW    TRUE
        )
        FetchContent_MakeAvailable(SDL3)
    endif()

    FetchContent_Declare(
        imgui
        GIT_REPOSITORY https://github.com/ocornut/imgui.git
        GIT_TAG        v1.93.1-docking
        GIT_SHALLOW    TRUE
    )
    FetchContent_MakeAvailable(imgui)

    add_library(xanadu_imgui STATIC
        ${imgui_SOURCE_DIR}/imgui.cpp
        ${imgui_SOURCE_DIR}/imgui_draw.cpp
        ${imgui_SOURCE_DIR}/imgui_tables.cpp
        ${imgui_SOURCE_DIR}/imgui_widgets.cpp
        ${imgui_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp
        ${imgui_SOURCE_DIR}/backends/imgui_impl_sdlrenderer3.cpp
    )
    target_include_directories(xanadu_imgui PUBLIC
        ${imgui_SOURCE_DIR}
        ${imgui_SOURCE_DIR}/backends
    )
    target_link_libraries(xanadu_imgui PUBLIC SDL3::SDL3)

    add_executable(xanadu-browser
        src/main.cpp
        src/ui/font_manager.cpp
        src/ui/pane_controller.cpp
        src/ui/bridge_renderer.cpp
        src/ui/inspector_panel.cpp
        src/ui/command_palette.cpp
        src/ui/app.cpp
    )
    target_link_libraries(xanadu-browser PRIVATE
        xanadu_net
        xanadu_core
        xanadu_ingest
        xanadu_js
        xanadu_layout
        xanadu_imgui
        SDL3::SDL3
        xanadu_compiler_flags
    )
    if(MSVC)
        target_link_options(xanadu-browser PRIVATE /STACK:8388608)
    endif()
endif()

# Minimal CLI smoke/fetch runner (Step 1 deliverable)
add_executable(xanadu-fetch
    src/cli_fetch_main.cpp
)
target_link_libraries(xanadu-fetch PRIVATE
    xanadu_net
    xanadu_compiler_flags
)

# ---------------------------------------------------------------------------
# Unit Tests (doctest via FetchContent, offline-safe fixtures)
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

    add_executable(test_net
        tests/test_net.cpp
    )
    target_link_libraries(test_net PRIVATE
        xanadu_net
        doctest::doctest
        xanadu_compiler_flags
    )
    target_compile_definitions(test_net PRIVATE
        XANADU_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures"
    )
    add_test(NAME test_net COMMAND test_net)

    add_executable(test_core
        tests/test_core.cpp
    )
    target_link_libraries(test_core PRIVATE
        xanadu_core
        doctest::doctest
        xanadu_compiler_flags
    )
    add_test(NAME test_core COMMAND test_core)

    add_executable(test_ingest
        tests/test_ingest.cpp
    )
    target_link_libraries(test_ingest PRIVATE
        xanadu_ingest
        doctest::doctest
        xanadu_compiler_flags
    )
    target_compile_definitions(test_ingest PRIVATE
        XANADU_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures"
    )
    add_test(NAME test_ingest COMMAND test_ingest)

    add_executable(test_layout
        tests/test_layout.cpp
    )
    target_link_libraries(test_layout PRIVATE
        xanadu_layout
        doctest::doctest
        xanadu_compiler_flags
    )
    add_test(NAME test_layout COMMAND test_layout)

    add_executable(test_js
        tests/test_js.cpp
    )
    target_link_libraries(test_js PRIVATE
        xanadu_js
        xanadu_ingest
        doctest::doctest
        xanadu_compiler_flags
    )
    target_compile_definitions(test_js PRIVATE
        XANADU_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures"
    )
    if(MSVC)
        target_link_options(test_js PRIVATE /STACK:8388608)
    endif()
    add_test(NAME test_js COMMAND test_js)

    add_executable(test_e2e_workflow
        tests/test_e2e_workflow.cpp
    )
    target_link_libraries(test_e2e_workflow PRIVATE
        xanadu_ingest
        xanadu_layout
        doctest::doctest
        xanadu_compiler_flags
    )
    target_compile_definitions(test_e2e_workflow PRIVATE
        XANADU_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures"
    )
    add_test(NAME test_e2e_workflow COMMAND test_e2e_workflow)
endif()
