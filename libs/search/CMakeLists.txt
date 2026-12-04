xanadu_add_library(
    NAME search
    DAG_RANK 35
    SOURCES
        src/search_index.cpp
    PUBLIC_DEPS
        Xanadu::core
        Xanadu::privacy
    PRIVATE_DEPS
        ${XANADU_SQLITE3_TARGET}
)

xanadu_add_test(
    NAME test_search
    SOURCES
        tests/test_search.cpp
    DEPS
        Xanadu::search
)
