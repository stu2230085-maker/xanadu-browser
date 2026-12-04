xanadu_add_library(
    NAME versioning
    DAG_RANK 35
    SOURCES
        src/snapshot_store.cpp
    PUBLIC_DEPS
        Xanadu::core
        Xanadu::privacy
    PRIVATE_DEPS
        ${XANADU_SQLITE3_TARGET}
)
