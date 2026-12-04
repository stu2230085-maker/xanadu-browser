xanadu_add_library(
    NAME core
    DAG_RANK 20
    SOURCES
        src/buffer_store.cpp
        src/piece_table.cpp
        src/annotation.cpp
        src/document.cpp
        src/link_store.cpp
        src/schema_migrator.cpp
    PUBLIC_DEPS
        Xanadu::foundation
    PRIVATE_DEPS
        ${XANADU_SQLITE3_TARGET}
)

xanadu_add_test(
    NAME test_core
    SOURCES
        tests/test_core.cpp
    DEPS
        Xanadu::core
)
