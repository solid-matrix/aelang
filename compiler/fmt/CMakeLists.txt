add_library(ae_fmt STATIC
    src/fmt.c
)

target_include_directories(ae_fmt
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(ae_fmt
    PUBLIC
        ae_common
        ae_syntax
    PRIVATE
        ae_build_options
)

if(BUILD_TESTING)
    add_executable(test_ae_fmt
        tests/test_fmt.c
    )
    target_link_libraries(test_ae_fmt
        PRIVATE
            ae_fmt
            ae_syntax
            ae_common
            ae_unity
            ae_build_options
    )
    get_filename_component(_ae_core_dir "${CMAKE_SOURCE_DIR}/../core" ABSOLUTE)
    target_compile_definitions(test_ae_fmt
        PRIVATE
            AE_CORE_LIB_DIR="${_ae_core_dir}"
    )
    add_test(NAME ae_fmt_unit COMMAND test_ae_fmt)
endif()
