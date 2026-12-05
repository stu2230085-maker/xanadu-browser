xanadu_add_library(
    NAME ext
    DAG_RANK 50
    SOURCES
        src/vim_navigator.cpp
        src/extension_host.cpp
    PUBLIC_DEPS
        Xanadu::core
        Xanadu::layout
    PRIVATE_DEPS
        qjs
)

xanadu_add_test(
    NAME test_ext
    SOURCES
        tests/test_ext.cpp
    DEPS
        Xanadu::ext
    MSVC_LARGE_STACK
)
