xanadu_add_library(
    NAME exporter
    DAG_RANK 35
    SOURCES
        src/document_exporter.cpp
    PUBLIC_DEPS
        Xanadu::core
)

xanadu_add_test(
    NAME test_exporter
    SOURCES
        tests/test_exporter.cpp
    DEPS
        Xanadu::exporter
)
