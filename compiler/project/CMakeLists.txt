add_library(ae_project STATIC
    src/fs_glob.c
    src/config.c
    src/graph.c
    src/selection.c
    src/project.c
)

target_include_directories(ae_project
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_link_libraries(ae_project
    PUBLIC
        ae_common
    PRIVATE
        ae_tomlc17
        ae_build_options
)

if(BUILD_TESTING)
    add_executable(test_ae_project
        tests/test_project.c
    )
    target_link_libraries(test_ae_project
        PRIVATE
            ae_project
            ae_common
            ae_unity
            ae_build_options
    )
    add_test(NAME ae_project_unit COMMAND test_ae_project)
endif()
