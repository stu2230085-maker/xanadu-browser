xanadu_add_library(
    NAME layout
    DAG_RANK 40
    SOURCES
        src/line_breaker.cpp
        src/table_layout.cpp
        src/math_layout.cpp
        src/layout_engine.cpp
        src/bridge_geometry.cpp
    PUBLIC_DEPS
        Xanadu::core
)

xanadu_add_test(
    NAME test_layout
    SOURCES
        tests/test_layout.cpp
    DEPS
        Xanadu::layout
)
