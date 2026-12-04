add_executable(xanadu-cli
    src/main.cpp
)
target_link_libraries(xanadu-cli PRIVATE
    Xanadu::engine
    xanadu_compiler_flags
)
