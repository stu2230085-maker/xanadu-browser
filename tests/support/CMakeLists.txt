add_library(xanadu_test_support STATIC
    src/mock_tor_control_server.cpp
    src/mock_socks5_server.cpp
)
target_include_directories(xanadu_test_support PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_link_libraries(xanadu_test_support PUBLIC
    Xanadu::foundation
)
if(WIN32)
    target_link_libraries(xanadu_test_support PRIVATE ws2_32)
endif()
if(MSVC)
    target_compile_options(xanadu_test_support PRIVATE /W4)
else()
    target_compile_options(xanadu_test_support PRIVATE -Wall -Wextra)
endif()
