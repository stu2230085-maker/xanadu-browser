xanadu_add_library(
    NAME versioning
    DAG_RANK 35
    SOURCES
        src/snapshot_store.cpp
        src/diff_engine.cpp
    PUBLIC_DEPS
        Xanadu::core
        Xanadu::privacy
    PRIVATE_DEPS
        ${XANADU_SQLITE3_TARGET}
)

xanadu_add_test(
    NAME test_versioning
    SOURCES
        tests/test_versioning.cpp
    DEPS
        Xanadu::versioning
)

