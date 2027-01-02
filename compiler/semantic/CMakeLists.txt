add_library(ae_semantic STATIC
    src/target.c
    src/sema_util.c
    src/scope.c
    src/type_pool.c
    src/type_layout.c
    src/const_repr.c
    src/builtins.c
    src/const_eval.c
    src/core_contract.c
    src/ffi.c
    src/generics.c
    src/check_expr.c
    src/check_stmt.c
    src/semantic.c
)

target_include_directories(ae_semantic
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_link_libraries(ae_semantic
    PUBLIC
        ae_common
        ae_syntax
    PRIVATE
        ae_build_options
)
if(UNIX AND NOT APPLE)
    target_link_libraries(ae_semantic PRIVATE m)
endif()

if(BUILD_TESTING)
    add_executable(test_ae_semantic
        tests/test_semantic.c
    )
    target_link_libraries(test_ae_semantic
        PRIVATE
            ae_semantic
            ae_project
            ae_syntax
            ae_common
            ae_unity
            ae_build_options
    )
    target_include_directories(test_ae_semantic
        PRIVATE
            "${CMAKE_SOURCE_DIR}/tests"
    )
    get_filename_component(_ae_core_dir "${CMAKE_SOURCE_DIR}/../core" ABSOLUTE)
    get_filename_component(_ae_runtime_dir "${CMAKE_SOURCE_DIR}/../runtime" ABSOLUTE)
    target_compile_definitions(test_ae_semantic
        PRIVATE
            AE_CORE_LIB_DIR="${_ae_core_dir}"
            AE_RUNTIME_LIB_DIR="${_ae_runtime_dir}"
    )
    add_test(NAME ae_semantic_unit COMMAND test_ae_semantic)
endif()
