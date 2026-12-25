add_library(solid_common STATIC
    src/memory.c
    src/string_view.c
    src/source.c
    src/diagnostic.c
)

target_include_directories(solid_common
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_link_libraries(solid_common
    PRIVATE
        solid_mimalloc
        solid_build_options
)

if(BUILD_TESTING)
    add_executable(test_solid_common
        tests/test_common.c
    )
    target_link_libraries(test_solid_common
        PRIVATE
            solid_common
            solid_unity
            solid_build_options
    )
    add_test(NAME solid_common_unit COMMAND test_solid_common)
endif()
