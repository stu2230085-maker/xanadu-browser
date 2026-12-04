set(_foundation_private_libs)
if(WIN32)
    list(APPEND _foundation_private_libs bcrypt)
endif()

xanadu_add_library(
    NAME foundation
    DAG_RANK 10
    SOURCES
        src/utf8.cpp
        src/crypto_sha256.cpp
        src/base64.cpp
        src/config.cpp
    PRIVATE_DEPS
        ${_foundation_private_libs}
)

xanadu_add_test(
    NAME test_foundation
    SOURCES
        tests/test_foundation.cpp
    DEPS
        Xanadu::foundation
)
