# Save/restore CMAKE_MSVC_RUNTIME_LIBRARY so LLVMConfig.cmake does not override project CRT settings.
set(_solid_saved_msvc_rt_defined FALSE)
if(DEFINED CMAKE_MSVC_RUNTIME_LIBRARY)
    set(_solid_saved_msvc_rt_defined TRUE)
    set(_solid_saved_msvc_rt "${CMAKE_MSVC_RUNTIME_LIBRARY}")
endif()

set(_solid_llvm_hints "")
if(CMAKE_C_COMPILER)
    get_filename_component(_solid_cc_dir "${CMAKE_C_COMPILER}" DIRECTORY)
    get_filename_component(_solid_cc_prefix "${_solid_cc_dir}" DIRECTORY)
    list(APPEND _solid_llvm_hints
        "${_solid_cc_prefix}/lib/cmake/llvm"
        "${_solid_cc_prefix}"
    )
endif()

find_package(LLVM CONFIG REQUIRED HINTS ${_solid_llvm_hints})
if(LLVM_VERSION_MAJOR LESS 18)
    message(FATAL_ERROR "solid_ir requires LLVM >= 18, found ${LLVM_PACKAGE_VERSION}")
endif()

if(_solid_saved_msvc_rt_defined)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "${_solid_saved_msvc_rt}")
else()
    unset(CMAKE_MSVC_RUNTIME_LIBRARY)
endif()

message(STATUS "solid_ir: Found LLVM ${LLVM_PACKAGE_VERSION} (${LLVM_DIR})")

set(SOLID_LLVM_LIBS "")
set(SOLID_LLVM_RUNTIME_DLL "")

if(TARGET LLVM-C)
    set(SOLID_LLVM_LIBS LLVM-C)
    if(WIN32)
        if(EXISTS "${LLVM_INSTALL_PREFIX}/bin/LLVM-C.dll")
            set(SOLID_LLVM_RUNTIME_DLL "${LLVM_INSTALL_PREFIX}/bin/LLVM-C.dll"
                CACHE INTERNAL "Path to LLVM-C.dll runtime library" FORCE)
        endif()
    endif()
elseif(TARGET LLVM)
    set(SOLID_LLVM_LIBS LLVM)
else()
    set(_solid_llvm_components Core Support Target TargetParser Passes Analysis BitWriter)
    if("X86" IN_LIST LLVM_TARGETS_TO_BUILD)
        list(APPEND _solid_llvm_components X86)
    endif()
    if("AArch64" IN_LIST LLVM_TARGETS_TO_BUILD)
        list(APPEND _solid_llvm_components AArch64)
    endif()
    llvm_map_components_to_libnames(SOLID_LLVM_LIBS ${_solid_llvm_components})
endif()

add_library(solid_ir STATIC
    src/ir_types.c
    src/ir_abi.c
    src/ir_const.c
    src/ir_codegen.c
    src/ir_main.c
)

target_include_directories(solid_ir
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_include_directories(solid_ir
    SYSTEM PRIVATE
        ${LLVM_INCLUDE_DIRS}
)

if("X86" IN_LIST LLVM_TARGETS_TO_BUILD)
    target_compile_definitions(solid_ir PRIVATE SOLID_LLVM_HAS_X86=1)
endif()
if("AArch64" IN_LIST LLVM_TARGETS_TO_BUILD)
    target_compile_definitions(solid_ir PRIVATE SOLID_LLVM_HAS_AARCH64=1)
endif()

target_link_libraries(solid_ir
    PUBLIC
        solid_common
        solid_semantic
    PRIVATE
        solid_build_options
        ${SOLID_LLVM_LIBS}
)

if(BUILD_TESTING)
    add_executable(test_solid_ir
        tests/test_ir.c
    )
    target_link_libraries(test_solid_ir
        PRIVATE
            solid_ir
            solid_semantic
            solid_project
            solid_syntax
            solid_common
            solid_unity
            solid_build_options
    )
    target_include_directories(test_solid_ir
        PRIVATE
            "${CMAKE_SOURCE_DIR}/tests"
    )
    get_filename_component(_solid_core_dir "${CMAKE_SOURCE_DIR}/../core" ABSOLUTE)
    target_compile_definitions(test_solid_ir
        PRIVATE
            SOLID_CORE_LIB_DIR="${_solid_core_dir}"
    )
    if(SOLID_LLVM_RUNTIME_DLL)
        add_custom_command(TARGET test_solid_ir POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${SOLID_LLVM_RUNTIME_DLL}"
                "$<TARGET_FILE_DIR:test_solid_ir>"
            COMMENT "Copying LLVM-C.dll for test_solid_ir"
        )
    endif()
    add_test(NAME solid_ir_unit COMMAND test_solid_ir)

    # IR-ABI-02: real host C compiler bidirectional ABI interop test
    add_executable(gen_ir_abi_obj
        tests/gen_ir_abi_obj.c
    )
    target_link_libraries(gen_ir_abi_obj
        PRIVATE
            solid_ir
            solid_semantic
            solid_project
            solid_syntax
            solid_common
            solid_build_options
    )
    target_include_directories(gen_ir_abi_obj
        PRIVATE
            "${CMAKE_SOURCE_DIR}/tests"
    )
    target_compile_definitions(gen_ir_abi_obj
        PRIVATE
            SOLID_CORE_LIB_DIR="${_solid_core_dir}"
    )
    if(SOLID_LLVM_RUNTIME_DLL)
        add_custom_command(TARGET gen_ir_abi_obj POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${SOLID_LLVM_RUNTIME_DLL}"
                "$<TARGET_FILE_DIR:gen_ir_abi_obj>"
            COMMENT "Copying LLVM-C.dll for gen_ir_abi_obj"
        )
    endif()

    file(GLOB_RECURSE _solid_core_sources CONFIGURE_DEPENDS
        "${CMAKE_SOURCE_DIR}/../core/project.solid.toml"
        "${CMAKE_SOURCE_DIR}/../core/src/*.sl"
    )
    set(_solid_abi_obj "${CMAKE_CURRENT_BINARY_DIR}/solid_abi_interop${CMAKE_C_OUTPUT_EXTENSION}")
    add_custom_command(
        OUTPUT "${_solid_abi_obj}"
        COMMAND $<TARGET_FILE:gen_ir_abi_obj> "${_solid_abi_obj}"
        DEPENDS gen_ir_abi_obj ${_solid_core_sources}
        COMMENT "Generating SOLID-LANG native object for C ABI interop test"
        VERBATIM
    )

    add_executable(test_solid_ir_abi
        tests/c_abi_interop.c
        "${_solid_abi_obj}"
    )
    target_link_libraries(test_solid_ir_abi
        PRIVATE
            solid_unity
            solid_build_options
    )
    add_test(NAME solid_ir_abi_interop COMMAND test_solid_ir_abi)
endif()
