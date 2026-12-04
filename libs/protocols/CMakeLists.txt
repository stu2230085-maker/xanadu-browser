xanadu_add_library(
    NAME protocols
    DAG_RANK 40
    SOURCES
        src/encoding_normalizer.cpp
        src/html_ingest.cpp
        src/gopher_ingest.cpp
        src/gemtext_ingest.cpp
        src/feed_ingest.cpp
        src/ingest_router.cpp
    PUBLIC_DEPS
        Xanadu::core
        Xanadu::net
    PRIVATE_DEPS
        ${XANADU_LEXBOR_TARGET}
)

xanadu_add_test(
    NAME test_protocols
    SOURCES
        tests/test_protocols.cpp
    DEPS
        Xanadu::protocols
    WITH_FIXTURES
)
