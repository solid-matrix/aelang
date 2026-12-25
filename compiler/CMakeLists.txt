cmake_minimum_required(VERSION 3.24)

project(solid_compiler
    VERSION 0.1.0
    LANGUAGES C
)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)


include(CTest)

option(SOLID_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
option(SOLID_ENABLE_ASAN_UBSAN "Enable ASan/UBSan on supported toolchains" OFF)

add_library(solid_build_options INTERFACE)

if(WIN32)
    target_compile_definitions(solid_build_options INTERFACE _CRT_SECURE_NO_WARNINGS)
endif()

if(MSVC)
    target_compile_options(solid_build_options INTERFACE
        /W4
        /utf-8
        /Zc:preprocessor
    )
    if(SOLID_WARNINGS_AS_ERRORS)
        target_compile_options(solid_build_options INTERFACE /WX)
    endif()
    if(SOLID_ENABLE_ASAN_UBSAN)
        target_compile_options(solid_build_options INTERFACE /fsanitize=address)
    endif()
else()
    target_compile_options(solid_build_options INTERFACE
        -Wall
        -Wextra
        -Wpedantic
        -Wshadow
        -Wstrict-prototypes
        -Wmissing-prototypes
        -Wformat=2
        -Wundef
        -Wcast-qual
        -Wwrite-strings
        -Wconversion
    )
    if(SOLID_WARNINGS_AS_ERRORS)
        target_compile_options(solid_build_options INTERFACE -Werror)
    endif()
    if(SOLID_ENABLE_ASAN_UBSAN)
        target_compile_options(solid_build_options INTERFACE
            -fsanitize=address,undefined
            -fno-omit-frame-pointer
        )
        target_link_options(solid_build_options INTERFACE
            -fsanitize=address,undefined
        )
    endif()
endif()

# M1 / M2 modules (in topological dependency order)
add_subdirectory(vendor)
add_subdirectory(common)
add_subdirectory(project)
add_subdirectory(syntax)
add_subdirectory(semantic)

# M3 modules
add_subdirectory(ir)
add_subdirectory(runtime)
add_subdirectory(cli)
