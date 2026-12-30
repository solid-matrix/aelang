add_library(ae_doc STATIC
    src/doc.c
)

target_include_directories(ae_doc
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(ae_doc
    PUBLIC
        ae_common
        ae_syntax
        ae_fmt
    PRIVATE
        ae_build_options
)

if(BUILD_TESTING)
    add_executable(test_ae_doc
        tests/test_doc.c
    )
    target_link_libraries(test_ae_doc
        PRIVATE
            ae_doc
            ae_fmt
            ae_syntax
            ae_common
            ae_unity
            ae_build_options
    )
    add_test(NAME ae_doc_unit COMMAND test_ae_doc)
endif()
