include(FetchContent)

FetchContent_Declare(
    stb
    GIT_REPOSITORY https://github.com/nothings/stb.git
    GIT_TAG        6b5799bae8a1fe3792691ef4b72ae26434c3e799
    GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(stb)

# Isolate third-party stb_image.h compilation into a dedicated private object/static library
# with warnings suppressed and only PNG/JPEG/GIF/BMP memory decoders enabled.
add_library(xanadu_stb_image STATIC
    src/stb_image_impl.cpp
)
target_include_directories(xanadu_stb_image PRIVATE
    ${stb_SOURCE_DIR}
)
target_compile_definitions(xanadu_stb_image PRIVATE
    STBI_NO_STDIO
    STBI_ONLY_PNG
    STBI_ONLY_JPEG
    STBI_ONLY_GIF
    STBI_ONLY_BMP
)
if(MSVC)
    target_compile_options(xanadu_stb_image PRIVATE /W0)
else()
    target_compile_options(xanadu_stb_image PRIVATE -w)
endif()

xanadu_add_library(
    NAME media
    DAG_RANK 35
    SOURCES
        src/image_cache.cpp
    PUBLIC_DEPS
        Xanadu::core
        Xanadu::privacy
        Xanadu::net
    PRIVATE_DEPS
        xanadu_stb_image
)

xanadu_add_test(
    NAME test_media
    SOURCES
        tests/test_media.cpp
    DEPS
        Xanadu::media
        xanadu_test_support
)

