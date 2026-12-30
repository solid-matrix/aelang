cmake_minimum_required(VERSION 3.24)

set(AE_VERSION_FILE "${CMAKE_CURRENT_LIST_DIR}/../VERSION")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${AE_VERSION_FILE}")
file(READ "${AE_VERSION_FILE}" AE_VERSION_STRING)
string(STRIP "${AE_VERSION_STRING}" AE_VERSION_STRING)
if(NOT AE_VERSION_STRING MATCHES "^([0-9]+\\.[0-9]+\\.[0-9]+)(-[0-9A-Za-z.-]+)?$")
    message(FATAL_ERROR "Invalid version in ${AE_VERSION_FILE}: '${AE_VERSION_STRING}'")
endif()
set(AE_CMAKE_VERSION "${CMAKE_MATCH_1}")

project(ae_compiler
    VERSION ${AE_CMAKE_VERSION}
    LANGUAGES C CXX
)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)


include(CTest)

option(AE_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
option(AE_ENABLE_ASAN_UBSAN "Enable ASan/UBSan on supported toolchains" OFF)
option(AE_STATIC_LLVM "Statically link LLVM component libraries into ae" OFF)
option(AE_USE_LLD "Prefer lld linker on Linux when available" ON)

# Match LLVM static libraries (/MT) on Windows MSVC ABI before configuring vendor/modules.
if(WIN32 AND AE_STATIC_LLVM AND NOT MINGW)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")
endif()

add_library(ae_build_options INTERFACE)

if(WIN32)
    target_compile_definitions(ae_build_options INTERFACE _CRT_SECURE_NO_WARNINGS)
elseif(UNIX AND NOT APPLE)
    target_compile_definitions(ae_build_options INTERFACE _XOPEN_SOURCE=700)
endif()

if(MSVC)
    target_compile_options(ae_build_options INTERFACE
        /W4
        /utf-8
        /Zc:preprocessor
    )
    if(AE_WARNINGS_AS_ERRORS)
        target_compile_options(ae_build_options INTERFACE /WX)
    endif()
    if(AE_ENABLE_ASAN_UBSAN)
        target_compile_options(ae_build_options INTERFACE /fsanitize=address)
    endif()
else()
    target_compile_options(ae_build_options INTERFACE
        -Wall
        -Wextra
        -Wpedantic
        -Wshadow
        $<$<COMPILE_LANGUAGE:C>:-Wstrict-prototypes>
        $<$<COMPILE_LANGUAGE:C>:-Wmissing-prototypes>
        -Wformat=2
        -Wundef
        -Wcast-qual
        -Wwrite-strings
        -Wconversion
    )
    if(AE_WARNINGS_AS_ERRORS)
        target_compile_options(ae_build_options INTERFACE -Werror)
    endif()
    if(AE_ENABLE_ASAN_UBSAN)
        target_compile_options(ae_build_options INTERFACE
            -fsanitize=address,undefined
            -fno-omit-frame-pointer
        )
        target_link_options(ae_build_options INTERFACE
            -fsanitize=address,undefined
        )
    endif()
    if(UNIX AND NOT APPLE AND AE_USE_LLD)
        find_program(_ae_lld_linker NAMES ld.lld)
        if(_ae_lld_linker)
            message(STATUS "ae_compiler: Using lld linker (${_ae_lld_linker})")
            target_link_options(ae_build_options INTERFACE -fuse-ld=lld)
        endif()
    endif()
endif()

# M1 / M2 modules (in topological dependency order)
add_subdirectory(vendor)
add_subdirectory(common)
add_subdirectory(project)
add_subdirectory(syntax)
add_subdirectory(fmt)
add_subdirectory(doc)
add_subdirectory(semantic)

# Determine host target triple (exposed to cli as AE_HOST_TARGET_STR).
# Windows defaults to the zero-dependency UCRT gnu target; MSVC remains selectable via --target.
if(WIN32)
    set(_ae_host_os "windows")
    set(_ae_host_abi "gnu")
elseif(APPLE)
    set(_ae_host_os "macos")
    set(_ae_host_abi "darwin")
else()
    set(_ae_host_os "linux")
    set(_ae_host_abi "gnu")
endif()

string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" _ae_proc_lc)
if(_ae_proc_lc MATCHES "^(amd64|x86_64|x64)$")
    set(_ae_host_arch "x86_64")
elseif(_ae_proc_lc MATCHES "^(arm64|aarch64)$")
    set(_ae_host_arch "aarch64")
elseif(_ae_proc_lc MATCHES "^(x86|i386|i686)$")
    set(_ae_host_arch "x86")
else()
    if(CMAKE_SIZEOF_VOID_P EQUAL 8)
        set(_ae_host_arch "x86_64")
    else()
        set(_ae_host_arch "x86")
    endif()
endif()

set(AE_HOST_OS "${_ae_host_os}" CACHE INTERNAL "Host OS name" FORCE)
set(AE_HOST_ARCH "${_ae_host_arch}" CACHE INTERNAL "Host CPU arch name" FORCE)
set(AE_HOST_TARGET "${_ae_host_os}-${_ae_host_arch}-${_ae_host_abi}"
    CACHE INTERNAL "Host target triple for aelang CLI" FORCE)

# M3 modules
add_subdirectory(ir)
add_subdirectory(cli)
