set(_privacy_private_libs)
if(WIN32)
    list(APPEND _privacy_private_libs ws2_32)
endif()

xanadu_add_library(
    NAME privacy
    DAG_RANK 25
    SOURCES
        src/tor_policy.cpp
        src/stream_isolation.cpp
        src/tracker_blocker.cpp
        src/tor_control_client.cpp
        src/tor_process_manager.cpp
        src/privacy_manager.cpp
        src/persistence_guard.cpp
    PUBLIC_DEPS
        Xanadu::foundation
    PRIVATE_DEPS
        ${_privacy_private_libs}
)

xanadu_add_test(
    NAME test_privacy
    SOURCES
        tests/test_privacy.cpp
    DEPS
        Xanadu::privacy
        xanadu_test_support
)
