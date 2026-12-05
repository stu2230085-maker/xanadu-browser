xanadu_add_library(
    NAME mcp
    DAG_RANK 55
    SOURCES
        src/mini_json.cpp
        src/mcp_server.cpp
    PUBLIC_DEPS
        Xanadu::core
        Xanadu::search
        Xanadu::graph
        Xanadu::versioning
)

xanadu_add_test(
    NAME test_mcp
    SOURCES
        tests/test_mcp.cpp
    DEPS
        Xanadu::mcp
)
