add_library(solid_semantic STATIC
    src/target.c
    src/scope.c
    src/types.c
    src/const_eval.c
    src/ffi_core.c
    src/generics.c
    src/check_expr.c
    src/check_stmt.c
    src/lower_hir.c
    src/semantic.c
)

target_include_directories(solid_semantic
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_link_libraries(solid_semantic
    PUBLIC
        solid_common
        solid_syntax
    PRIVATE
        solid_build_options
)

if(BUILD_TESTING)
    add_executable(test_solid_semantic
        tests/test_semantic.c
    )
    target_link_libraries(test_solid_semantic
        PRIVATE
            solid_semantic
            solid_project
            solid_syntax
            solid_common
            solid_unity
            solid_build_options
    )
    target_include_directories(test_solid_semantic
        PRIVATE
            "${CMAKE_SOURCE_DIR}/tests"
    )
    get_filename_component(_solid_core_dir "${CMAKE_SOURCE_DIR}/../core" ABSOLUTE)
    target_compile_definitions(test_solid_semantic
        PRIVATE
            SOLID_CORE_LIB_DIR="${_solid_core_dir}"
    )
    add_test(NAME solid_semantic_unit COMMAND test_solid_semantic)
endif()
