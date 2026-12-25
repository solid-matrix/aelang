# Determine host target triple for runtime archive placement (<build>/lib/<host_target>/)
if(WIN32)
    set(_solid_rt_os "windows")
    if(MINGW)
        set(_solid_rt_abi "gnu")
    else()
        set(_solid_rt_abi "msvc")
    endif()
elseif(APPLE)
    set(_solid_rt_os "macos")
    set(_solid_rt_abi "darwin")
else()
    set(_solid_rt_os "linux")
    set(_solid_rt_abi "gnu")
endif()

string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" _solid_proc_lc)
if(_solid_proc_lc MATCHES "^(amd64|x86_64|x64)$")
    set(_solid_rt_arch "x86_64")
elseif(_solid_proc_lc MATCHES "^(arm64|aarch64)$")
    set(_solid_rt_arch "aarch64")
elseif(_solid_proc_lc MATCHES "^(x86|i386|i686)$")
    set(_solid_rt_arch "x86")
else()
    if(CMAKE_SIZEOF_VOID_P EQUAL 8)
        set(_solid_rt_arch "x86_64")
    else()
        set(_solid_rt_arch "x86")
    endif()
endif()

set(SOLID_HOST_TARGET "${_solid_rt_os}-${_solid_rt_arch}-${_solid_rt_abi}"
    CACHE INTERNAL "Host target triple for SOLID-LANG runtime placement" FORCE)

# Pure target runtime library: MUST NOT inherit host sanitizers (ASan/UBSan) or debug CRT.
add_library(solid_rt STATIC
    src/solid_rt.c
)

set_target_properties(solid_rt PROPERTIES
    OUTPUT_NAME "solid_rt"
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib/${SOLID_HOST_TARGET}"
    MSVC_RUNTIME_LIBRARY "MultiThreaded"
)

if(MSVC)
    target_compile_options(solid_rt PRIVATE /W4 /utf-8 /Zc:preprocessor)
    if(SOLID_WARNINGS_AS_ERRORS)
        target_compile_options(solid_rt PRIVATE /WX)
    endif()
else()
    target_compile_options(solid_rt PRIVATE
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
    if(NOT WIN32)
        target_compile_options(solid_rt PRIVATE -fvisibility=hidden -fPIC)
    endif()
    if(SOLID_WARNINGS_AS_ERRORS)
        target_compile_options(solid_rt PRIVATE -Werror)
    endif()
endif()
