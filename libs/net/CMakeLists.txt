set(_net_private_libs
    CURL::libcurl
    ${XANADU_SQLITE3_TARGET}
)
if(WIN32)
    list(APPEND _net_private_libs ws2_32)
endif()

xanadu_add_library(
    NAME net
    DAG_RANK 30
    SOURCES
        src/uri.cpp
        src/tofu_store.cpp
        src/gemini_client.cpp
        src/fetcher.cpp
        src/async_fetch_pool.cpp
    PUBLIC_DEPS
        Xanadu::foundation
        Xanadu::core
        Xanadu::privacy
        Threads::Threads
    PRIVATE_DEPS
        ${_net_private_libs}
)

xanadu_add_test(
    NAME test_net
    SOURCES
        tests/test_net.cpp
    DEPS
        Xanadu::net
    WITH_FIXTURES
)

xanadu_add_test(
    NAME test_net_tor
    SOURCES
        tests/test_net_tor.cpp
    DEPS
        Xanadu::net
        xanadu_test_support
)

xanadu_add_test(
    NAME test_net_gemini
    SOURCES
        tests/test_net_gemini.cpp
    DEPS
        Xanadu::net
)
