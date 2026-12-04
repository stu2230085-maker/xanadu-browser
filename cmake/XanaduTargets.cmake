# cmake/XanaduTargets.cmake
# Uniform C++20 target helpers enforcing headless isolation and strict upward DAG ranks.

if(NOT TARGET xanadu_compiler_flags)
    add_library(xanadu_compiler_flags INTERFACE)
    target_compile_features(xanadu_compiler_flags INTERFACE cxx_std_20)
    if(MSVC)
        target_compile_options(xanadu_compiler_flags INTERFACE
            /utf-8
            /Zc:__cplusplus
            /permissive-
            /W4
        )
        target_compile_definitions(xanadu_compiler_flags INTERFACE
            NOMINMAX
            WIN32_LEAN_AND_MEAN
            _CRT_SECURE_NO_WARNINGS
        )
    else()
        target_compile_options(xanadu_compiler_flags INTERFACE
            -Wall
            -Wextra
            -Wpedantic
            -Wconversion
            -Wsign-conversion
        )
    endif()
endif()

function(xanadu_add_library)
    set(options INTERFACE_ONLY)
    set(oneValueArgs NAME DAG_RANK)
    set(multiValueArgs SOURCES PUBLIC_DEPS PRIVATE_DEPS PUBLIC_INCLUDES PRIVATE_INCLUDES)
    cmake_parse_arguments(XLIB "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

    if(NOT XLIB_NAME)
        message(FATAL_ERROR "xanadu_add_library: NAME is required")
    endif()
    if(NOT DEFINED XLIB_DAG_RANK)
        message(FATAL_ERROR "xanadu_add_library(${XLIB_NAME}): DAG_RANK is required")
    endif()

    set(_target "xanadu_${XLIB_NAME}")
    if(XLIB_INTERFACE_ONLY)
        add_library(${_target} INTERFACE)
    else()
        add_library(${_target} STATIC ${XLIB_SOURCES})
    endif()
    add_library(Xanadu::${XLIB_NAME} ALIAS ${_target})
    set_target_properties(${_target} PROPERTIES XANADU_DAG_RANK "${XLIB_DAG_RANK}")

    # Enforce (1) zero SDL3/ImGui leakage in libs/, and (2) strict upward DAG rank order
    foreach(_dep IN LISTS XLIB_PUBLIC_DEPS XLIB_PRIVATE_DEPS)
        if(_dep MATCHES "(^|::)(SDL3|.*imgui.*)")
            message(FATAL_ERROR
                "Headless violation: libs/${XLIB_NAME} must NOT depend on UI target '${_dep}'")
        endif()
        if(TARGET "${_dep}")
            get_target_property(_aliased "${_dep}" ALIASED_TARGET)
            if(_aliased)
                set(_resolved "${_aliased}")
            else()
                set(_resolved "${_dep}")
            endif()
            get_target_property(_dep_rank "${_resolved}" XANADU_DAG_RANK)
            if(_dep_rank AND NOT (_dep_rank LESS XLIB_DAG_RANK))
                message(FATAL_ERROR
                    "DAG violation: Xanadu::${XLIB_NAME} (rank ${XLIB_DAG_RANK}) cannot depend on "
                    "${_dep} (rank ${_dep_rank}). Dependencies must flow strictly upward.")
            endif()
        endif()
    endforeach()

    if(XLIB_INTERFACE_ONLY)
        target_include_directories(${_target} INTERFACE
            "${CMAKE_CURRENT_SOURCE_DIR}/include"
            ${XLIB_PUBLIC_INCLUDES}
        )
        target_link_libraries(${_target} INTERFACE
            xanadu_compiler_flags
            ${XLIB_PUBLIC_DEPS}
        )
    else()
        target_include_directories(${_target}
            PUBLIC
                "${CMAKE_CURRENT_SOURCE_DIR}/include"
                ${XLIB_PUBLIC_INCLUDES}
            PRIVATE
                "${CMAKE_CURRENT_SOURCE_DIR}/src"
                ${XLIB_PRIVATE_INCLUDES}
        )
        target_link_libraries(${_target}
            PUBLIC
                xanadu_compiler_flags
                ${XLIB_PUBLIC_DEPS}
            PRIVATE
                ${XLIB_PRIVATE_DEPS}
        )
    endif()
endfunction()

function(xanadu_add_test)
    if(NOT XANADU_BUILD_TESTS)
        return()
    endif()

    set(options WITH_FIXTURES MSVC_LARGE_STACK)
    set(oneValueArgs NAME)
    set(multiValueArgs SOURCES DEPS)
    cmake_parse_arguments(XTEST "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

    if(NOT XTEST_NAME)
        message(FATAL_ERROR "xanadu_add_test: NAME is required")
    endif()

    add_executable(${XTEST_NAME} ${XTEST_SOURCES})
    target_link_libraries(${XTEST_NAME} PRIVATE
        ${XTEST_DEPS}
        doctest::doctest
        xanadu_compiler_flags
    )
    if(XTEST_WITH_FIXTURES)
        target_compile_definitions(${XTEST_NAME} PRIVATE
            XANADU_FIXTURES_DIR="${CMAKE_SOURCE_DIR}/tests/fixtures"
        )
    endif()
    if(XTEST_MSVC_LARGE_STACK AND MSVC)
        target_link_options(${XTEST_NAME} PRIVATE /STACK:8388608)
    endif()
    add_test(NAME ${XTEST_NAME} COMMAND ${XTEST_NAME})
endfunction()
