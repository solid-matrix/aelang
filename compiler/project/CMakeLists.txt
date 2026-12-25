add_library(solid_project STATIC
    src/fs_glob.c
    src/config.c
    src/graph.c
    src/selection.c
    src/project.c
)

target_include_directories(solid_project
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_link_libraries(solid_project
    PUBLIC
        solid_common
    PRIVATE
        solid_tomlc17
        solid_build_options
)

if(BUILD_TESTING)
    add_executable(test_solid_project
        tests/test_project.c
    )
    target_link_libraries(test_solid_project
        PRIVATE
            solid_project
            solid_common
            solid_unity
            solid_build_options
    )
    add_test(NAME solid_project_unit COMMAND test_solid_project)
endif()
