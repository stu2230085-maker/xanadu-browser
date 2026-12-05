xanadu_add_library(
    NAME graph
    DAG_RANK 35
    SOURCES
        src/knowledge_graph.cpp
    PUBLIC_DEPS
        Xanadu::core
)

xanadu_add_test(
    NAME test_graph
    SOURCES
        tests/test_graph.cpp
    DEPS
        Xanadu::graph
)
