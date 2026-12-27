add_library(ae_syntax STATIC
    src/scanner.c
    src/parser.c
)

target_include_directories(ae_syntax
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_link_libraries(ae_syntax
    PUBLIC
        ae_common
    PRIVATE
        ae_build_options
)

if(BUILD_TESTING)
    add_executable(test_ae_syntax
        tests/test_syntax.c
        tests/test_syntax_lex.c
        tests/test_syntax_ast.c
        tests/test_syntax_diag.c
    )
    target_link_libraries(test_ae_syntax
        PRIVATE
            ae_syntax
            ae_common
            ae_unity
            ae_build_options
    )
    file(GLOB_RECURSE core_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../../core/src/*.ae")
    if(NOT core_sources)
        message(FATAL_ERROR "No aelang sources found for the syntax corpus")
    endif()
    list(JOIN core_sources "\",\n    \"" core_paths)
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/syntax_corpus.inc"
        CONTENT "    \"${core_paths}\"\n")
    target_include_directories(test_ae_syntax PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
    add_test(NAME ae_syntax_unit COMMAND test_ae_syntax)
endif()
