add_library(ae_common STATIC
    src/memory.c
    src/string_view.c
    src/source.c
    src/diagnostic.c
    src/hash_table.c
)

target_include_directories(ae_common
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_link_libraries(ae_common
    PRIVATE
        ae_mimalloc
        ae_build_options
)

if(BUILD_TESTING)
    add_executable(test_ae_common
        tests/test_common.c
    )
    target_link_libraries(test_ae_common
        PRIVATE
            ae_common
            ae_unity
            ae_build_options
    )
    add_test(NAME ae_common_unit COMMAND test_ae_common)
endif()
