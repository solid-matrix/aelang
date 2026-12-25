add_library(solid_cli_core STATIC
    src/cli_args.c
    src/cli_env.c
    src/cli_diag.c
    src/cli_process.c
    src/cli_link.c
    src/cli_pipeline.c
)

target_include_directories(solid_cli_core
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_link_libraries(solid_cli_core
    PUBLIC
        solid_common
        solid_project
        solid_syntax
        solid_semantic
        solid_ir
    PRIVATE
        solid_build_options
)

target_compile_definitions(solid_cli_core
    PRIVATE
        SOLID_VERSION_STRING="${PROJECT_VERSION}"
        SOLID_HOST_TARGET_STR="${SOLID_HOST_TARGET}"
)

add_executable(solid_cli
    src/main.c
)

set_target_properties(solid_cli PROPERTIES
    OUTPUT_NAME "solid"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)

target_link_libraries(solid_cli
    PRIVATE
        solid_cli_core
        solid_build_options
)

add_dependencies(solid_cli solid_rt)

if(SOLID_LLVM_RUNTIME_DLL)
    add_custom_command(TARGET solid_cli POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${SOLID_LLVM_RUNTIME_DLL}"
            "$<TARGET_FILE_DIR:solid_cli>"
        COMMENT "Copying LLVM-C.dll for solid_cli"
    )
endif()

if(BUILD_TESTING)
    add_executable(test_solid_cli
        tests/test_cli.c
    )
    target_link_libraries(test_solid_cli
        PRIVATE
            solid_cli_core
            solid_unity
            solid_build_options
    )
    target_compile_definitions(test_solid_cli
        PRIVATE
            SOLID_CORE_LIB_DIR="${CMAKE_SOURCE_DIR}/../core"
            SOLID_BUILD_ROOT_DIR="${CMAKE_BINARY_DIR}"
            SOLID_HOST_TARGET_STR="${SOLID_HOST_TARGET}"
    )
    add_dependencies(test_solid_cli solid_rt solid_cli)
    if(SOLID_LLVM_RUNTIME_DLL)
        add_custom_command(TARGET test_solid_cli POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${SOLID_LLVM_RUNTIME_DLL}"
                "$<TARGET_FILE_DIR:test_solid_cli>"
            COMMENT "Copying LLVM-C.dll for test_solid_cli"
        )
    endif()
    add_test(NAME solid_cli_unit COMMAND test_solid_cli)
endif()
