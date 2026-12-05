xanadu_add_library(
    NAME engine
    DAG_RANK 60
    SOURCES
        src/navigation_history.cpp
        src/tab_manager.cpp
        src/command_bus.cpp
        src/session_store.cpp
        src/workspace.cpp
    PUBLIC_DEPS
        Xanadu::core
        Xanadu::net
        Xanadu::search
        Xanadu::media
        Xanadu::versioning
        Xanadu::graph
        Xanadu::protocols
        Xanadu::layout
        Xanadu::js
        Xanadu::ext
    PRIVATE_DEPS
        ${XANADU_SQLITE3_TARGET}
)

xanadu_add_test(
    NAME test_engine
    SOURCES
        tests/test_engine.cpp
    DEPS
        Xanadu::engine
    WITH_FIXTURES
    MSVC_LARGE_STACK
)

xanadu_add_test(
    NAME test_e2e_workflow
    SOURCES
        tests/test_e2e_workflow.cpp
    DEPS
        Xanadu::engine
    WITH_FIXTURES
    MSVC_LARGE_STACK
)
