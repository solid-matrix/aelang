set(MI_BUILD_SHARED OFF CACHE BOOL "" FORCE)
set(MI_BUILD_STATIC ON CACHE BOOL "" FORCE)
set(MI_BUILD_OBJECT OFF CACHE BOOL "" FORCE)
set(MI_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(MI_OVERRIDE OFF CACHE BOOL "" FORCE)

if(AE_ENABLE_ASAN_UBSAN)
    set(MI_TRACK_ASAN ON CACHE BOOL "" FORCE)
else()
    set(MI_TRACK_ASAN OFF CACHE BOOL "" FORCE)
endif()

add_subdirectory(mimalloc)

# mimalloc unix/prim.c calls syscall()/madvise(), which glibc hides under strict -std=c11 (CMAKE_C_EXTENSIONS OFF).
if(UNIX AND NOT APPLE AND TARGET mimalloc-static)
    target_compile_definitions(mimalloc-static PRIVATE _GNU_SOURCE)
endif()

add_library(ae_mimalloc INTERFACE)
target_link_libraries(ae_mimalloc INTERFACE mimalloc-static)

add_library(ae_tomlc17 STATIC
    "${CMAKE_CURRENT_SOURCE_DIR}/tomlc17/src/tomlc17.c"
)
target_include_directories(ae_tomlc17 PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/tomlc17/src"
)
if(WIN32)
    target_compile_definitions(ae_tomlc17 PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
set_target_properties(ae_tomlc17 PROPERTIES
    C_STANDARD 17
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF
)

if(BUILD_TESTING)
    add_library(ae_unity STATIC
        "${CMAKE_CURRENT_SOURCE_DIR}/unity/src/unity.c"
    )
    target_include_directories(ae_unity PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/unity/src"
    )
    set_target_properties(ae_unity PROPERTIES
        C_STANDARD 11
        C_STANDARD_REQUIRED ON
        C_EXTENSIONS OFF
    )
endif()
