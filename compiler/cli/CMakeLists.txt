add_library(ae_cli_core STATIC
    src/cli_args.c
    src/cli_cache.c
    src/cli_env.c
    src/cli_diag.c
    src/cli_process.c
    src/cli_link.c
    src/cli_init.c
    src/cli_fmt.c
    src/cli_doc.c
    src/cli_test.c
    src/cli_pipeline.c
)

target_include_directories(ae_cli_core
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_link_libraries(ae_cli_core
    PUBLIC
        ae_common
        ae_project
        ae_syntax
        ae_fmt
        ae_doc
        ae_semantic
        ae_ir
    PRIVATE
        ae_build_options
)

target_compile_definitions(ae_cli_core
    PRIVATE
        AE_VERSION_STRING="${AE_VERSION_STRING}"
        AE_HOST_TARGET_STR="${AE_HOST_TARGET}"
)

add_executable(ae_cli
    src/main.c
)

set_target_properties(ae_cli PROPERTIES
    OUTPUT_NAME "ae"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)

target_link_libraries(ae_cli
    PRIVATE
        ae_cli_core
        ae_build_options
)

if(AE_LLVM_RUNTIME_DLL)
    add_custom_command(TARGET ae_cli POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${AE_LLVM_RUNTIME_DLL}"
            "$<TARGET_FILE_DIR:ae_cli>"
        COMMENT "Copying LLVM-C.dll for ae_cli"
    )
endif()

if(BUILD_TESTING)
    add_executable(test_ae_cli
        tests/test_cli.c
    )
    target_link_libraries(test_ae_cli
        PRIVATE
            ae_cli_core
            ae_unity
            ae_build_options
    )
    get_filename_component(_ae_default_sysroot "${CMAKE_SOURCE_DIR}/../sysroot" ABSOLUTE)
    set(AE_SYSROOT_LIB_DIR "${_ae_default_sysroot}" CACHE PATH "Sysroot directory used by CLI cross-compilation tests")
    target_compile_definitions(test_ae_cli
        PRIVATE
            AE_VERSION_STRING="${AE_VERSION_STRING}"
            AE_CORE_LIB_DIR="${CMAKE_SOURCE_DIR}/../core"
            AE_RUNTIME_LIB_DIR="${CMAKE_SOURCE_DIR}/../runtime"
            AE_SYSROOT_LIB_DIR="${AE_SYSROOT_LIB_DIR}"
            AE_BUILD_ROOT_DIR="${CMAKE_BINARY_DIR}"
            AE_HOST_TARGET_STR="${AE_HOST_TARGET}"
    )
    add_dependencies(test_ae_cli ae_cli)
    if(AE_LLVM_RUNTIME_DLL)
        add_custom_command(TARGET test_ae_cli POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${AE_LLVM_RUNTIME_DLL}"
                "$<TARGET_FILE_DIR:test_ae_cli>"
            COMMENT "Copying LLVM-C.dll for test_ae_cli"
        )
    endif()
    add_test(NAME ae_cli_unit COMMAND test_ae_cli)
endif()
