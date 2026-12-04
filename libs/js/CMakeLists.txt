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

xanadu_add_library(
    NAME js
    DAG_RANK 45
    SOURCES
        src/js_runtime.cpp
        src/dom_proxy.cpp
        src/xanadu_api.cpp
    PUBLIC_DEPS
        Xanadu::core
    PRIVATE_DEPS
        qjs
)

xanadu_add_test(
    NAME test_js
    SOURCES
        tests/test_js.cpp
    DEPS
        Xanadu::js
        Xanadu::protocols
    WITH_FIXTURES
    MSVC_LARGE_STACK
)
