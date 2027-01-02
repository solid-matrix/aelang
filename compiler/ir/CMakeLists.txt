# Save/restore CMAKE_MSVC_RUNTIME_LIBRARY so LLVMConfig.cmake does not override project CRT settings.
set(_ae_saved_msvc_rt_defined FALSE)
if(DEFINED CMAKE_MSVC_RUNTIME_LIBRARY)
    set(_ae_saved_msvc_rt_defined TRUE)
    set(_ae_saved_msvc_rt "${CMAKE_MSVC_RUNTIME_LIBRARY}")
endif()

set(_ae_llvm_hints "")
if(AE_STATIC_LLVM)
    if(DEFINED ENV{AE_LLVM_STATIC_DIR} AND NOT "$ENV{AE_LLVM_STATIC_DIR}" STREQUAL "")
        list(APPEND _ae_llvm_hints
            "$ENV{AE_LLVM_STATIC_DIR}/lib/cmake/llvm"
            "$ENV{AE_LLVM_STATIC_DIR}"
        )
    endif()
    file(GLOB _ae_local_static_llvms LIST_DIRECTORIES TRUE
        "${CMAKE_SOURCE_DIR}/.deps/llvm-*-static/${AE_HOST_OS}-${AE_HOST_ARCH}")
    list(SORT _ae_local_static_llvms ORDER DESCENDING)
    foreach(_ae_dir IN LISTS _ae_local_static_llvms)
        if(IS_DIRECTORY "${_ae_dir}")
            list(APPEND _ae_llvm_hints
                "${_ae_dir}/lib/cmake/llvm"
                "${_ae_dir}"
            )
        endif()
    endforeach()
endif()
if(CMAKE_C_COMPILER)
    get_filename_component(_ae_cc_dir "${CMAKE_C_COMPILER}" DIRECTORY)
    get_filename_component(_ae_cc_prefix "${_ae_cc_dir}" DIRECTORY)
    list(APPEND _ae_llvm_hints
        "${_ae_cc_prefix}/lib/cmake/llvm"
        "${_ae_cc_prefix}"
    )
endif()

find_package(LLVM CONFIG REQUIRED HINTS ${_ae_llvm_hints})
if(LLVM_VERSION_MAJOR LESS 18)
    message(FATAL_ERROR "ae_ir requires LLVM >= 18, found ${LLVM_PACKAGE_VERSION}")
endif()

if(_ae_saved_msvc_rt_defined)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "${_ae_saved_msvc_rt}")
else()
    unset(CMAKE_MSVC_RUNTIME_LIBRARY)
endif()

set(AE_LLVM_LIBS "")
set(AE_LLD_LIBS "")
set(AE_LLD_INCLUDE_DIRS "")
set(AE_LLVM_RUNTIME_DLL "" CACHE INTERNAL "Path to LLVM-C.dll runtime library" FORCE)
set(_ae_use_static_llvm FALSE)
set(_ae_has_embedded_lld FALSE)

if(AE_STATIC_LLVM)
    set(_ae_use_static_llvm TRUE)
elseif(TARGET LLVM-C)
    set(AE_LLVM_LIBS LLVM-C)
    if(WIN32)
        if(EXISTS "${LLVM_INSTALL_PREFIX}/bin/LLVM-C.dll")
            set(AE_LLVM_RUNTIME_DLL "${LLVM_INSTALL_PREFIX}/bin/LLVM-C.dll"
                CACHE INTERNAL "Path to LLVM-C.dll runtime library" FORCE)
        endif()
    endif()
elseif(TARGET LLVM)
    set(AE_LLVM_LIBS LLVM)
else()
    set(_ae_use_static_llvm TRUE)
endif()

if(_ae_use_static_llvm)
    set(_ae_llvm_components Core Support Target TargetParser Passes Analysis BitWriter Object)
    if("X86" IN_LIST LLVM_TARGETS_TO_BUILD)
        list(APPEND _ae_llvm_components X86)
    endif()
    if("AArch64" IN_LIST LLVM_TARGETS_TO_BUILD)
        list(APPEND _ae_llvm_components AArch64)
    endif()
    llvm_map_components_to_libnames(AE_LLVM_LIBS ${_ae_llvm_components})

    # Discover LLD in the same prefix as LLVM for in-process linking (COFF/ELF/MinGW/MachO).
    set(_ae_lld_hints
        "${LLVM_INSTALL_PREFIX}/lib/cmake/lld"
        "${LLVM_DIR}/../lld"
    )
    find_package(LLD CONFIG QUIET HINTS ${_ae_lld_hints})
    if(TARGET lldCommon AND TARGET lldCOFF AND TARGET lldELF AND TARGET lldMinGW AND TARGET lldMachO)
        # Skip embedded LLD if WindowsManifest requires missing LibXml2 (e.g. unpatched official Windows tarball).
        set(_ae_lld_usable TRUE)
        if(TARGET LLVMWindowsManifest)
            get_target_property(_ae_wm_libs LLVMWindowsManifest INTERFACE_LINK_LIBRARIES)
            if(_ae_wm_libs AND _ae_wm_libs MATCHES "LibXml2::LibXml2" AND NOT TARGET LibXml2::LibXml2)
                set(_ae_lld_usable FALSE)
                message(STATUS "ae_ir: Skipping embedded LLD because LLVMWindowsManifest requires missing LibXml2 (use Plan A build-llvm script)")
            endif()
        endif()
        if(_ae_lld_usable)
            set(AE_LLD_LIBS lldCOFF lldELF lldMinGW lldMachO lldCommon)
            set(AE_LLD_INCLUDE_DIRS ${LLD_INCLUDE_DIRS})
            set(_ae_has_embedded_lld TRUE)
        endif()
    endif()

    # Official Windows LLVM prebuilt packages sometimes embed the CI machine's absolute path
    # to Enterprise VS diaguids.lib inside LLVMDebugInfoPDB's INTERFACE_LINK_LIBRARIES.
    # Strip any non-existent hardcoded diaguids.lib path (Plan A builds disable DIA SDK).
    if(WIN32 AND TARGET LLVMDebugInfoPDB)
        get_target_property(_ae_pdb_libs LLVMDebugInfoPDB INTERFACE_LINK_LIBRARIES)
        if(_ae_pdb_libs)
            set(_ae_pdb_fixed "")
            foreach(_lib IN LISTS _ae_pdb_libs)
                if(_lib MATCHES "diaguids\\.lib$" AND NOT EXISTS "${_lib}")
                    continue()
                endif()
                list(APPEND _ae_pdb_fixed "${_lib}")
            endforeach()
            set_target_properties(LLVMDebugInfoPDB PROPERTIES INTERFACE_LINK_LIBRARIES "${_ae_pdb_fixed}")
        endif()
    endif()

    if(_ae_has_embedded_lld)
        message(STATUS "ae_ir: Found LLVM ${LLVM_PACKAGE_VERSION} (${LLVM_DIR}) [STATIC + EMBEDDED ARCHIVE + EMBEDDED LLD]")
    else()
        message(STATUS "ae_ir: Found LLVM ${LLVM_PACKAGE_VERSION} (${LLVM_DIR}) [STATIC + EMBEDDED ARCHIVE]")
    endif()
else()
    message(STATUS "ae_ir: Found LLVM ${LLVM_PACKAGE_VERSION} (${LLVM_DIR}) [SHARED: ${AE_LLVM_LIBS}]")
endif()

set(_ae_ir_sources
    src/ir_util.c
    src/ir_reach.c
    src/ir_types.c
    src/ir_abi.c
    src/ir_const.c
    src/ir_debug.c
    src/ir_runtime.c
    src/ir_simd.c
    src/ir_intrinsic.c
    src/ir_codegen.c
    src/ir_main.c
)
if(_ae_use_static_llvm)
    list(APPEND _ae_ir_sources src/ir_tools_llvm.cpp)
else()
    list(APPEND _ae_ir_sources src/ir_tools_stub.c)
endif()

add_library(ae_ir STATIC ${_ae_ir_sources})

if(_ae_use_static_llvm)
    if(MSVC)
        set_source_files_properties(src/ir_tools_llvm.cpp PROPERTIES
            COMPILE_OPTIONS "/std:c++17;/EHs-c-;/GR-"
        )
    else()
        set_source_files_properties(src/ir_tools_llvm.cpp PROPERTIES
            COMPILE_OPTIONS "-std=c++17;-fno-exceptions;-fno-rtti"
        )
    endif()
    if(_ae_has_embedded_lld)
        target_compile_definitions(ae_ir PRIVATE AE_IR_HAS_EMBEDDED_LLD=1)
    endif()
endif()

target_include_directories(ae_ir
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_include_directories(ae_ir
    SYSTEM PRIVATE
        ${LLVM_INCLUDE_DIRS}
        ${AE_LLD_INCLUDE_DIRS}
)

target_compile_definitions(ae_ir PRIVATE
    AE_LLVM_VERSION_MAJOR=${LLVM_VERSION_MAJOR}
    AE_VERSION_STRING="${AE_VERSION_STRING}"
)
if("X86" IN_LIST LLVM_TARGETS_TO_BUILD)
    target_compile_definitions(ae_ir PRIVATE AE_LLVM_HAS_X86=1)
endif()
if("AArch64" IN_LIST LLVM_TARGETS_TO_BUILD)
    target_compile_definitions(ae_ir PRIVATE AE_LLVM_HAS_AARCH64=1)
endif()

target_link_libraries(ae_ir
    PUBLIC
        ae_common
        ae_semantic
    PRIVATE
        ae_build_options
        ${AE_LLD_LIBS}
        ${AE_LLVM_LIBS}
)

if(_ae_use_static_llvm)
    if(WIN32 AND NOT MINGW)
        if(MSVC)
            target_link_options(ae_ir INTERFACE /OPT:REF /OPT:ICF)
        else()
            target_link_options(ae_ir INTERFACE -Wl,/OPT:REF -Wl,/OPT:ICF)
        endif()
    elseif(APPLE)
        target_link_options(ae_ir INTERFACE -Wl,-dead_strip)
    else()
        target_link_options(ae_ir INTERFACE -Wl,--gc-sections)
    endif()
endif()

if(BUILD_TESTING)
    add_executable(test_ae_ir
        tests/test_ir.c
    )
    target_link_libraries(test_ae_ir
        PRIVATE
            ae_ir
            ae_semantic
            ae_project
            ae_syntax
            ae_common
            ae_unity
            ae_build_options
    )
    target_include_directories(test_ae_ir
        PRIVATE
            "${CMAKE_SOURCE_DIR}/tests"
    )
    get_filename_component(_ae_core_dir "${CMAKE_SOURCE_DIR}/../core" ABSOLUTE)
    get_filename_component(_ae_runtime_dir "${CMAKE_SOURCE_DIR}/../runtime" ABSOLUTE)
    target_compile_definitions(test_ae_ir
        PRIVATE
            AE_CORE_LIB_DIR="${_ae_core_dir}"
            AE_RUNTIME_LIB_DIR="${_ae_runtime_dir}"
            AE_LLVM_VERSION_MAJOR=${LLVM_VERSION_MAJOR}
    )
    if(AE_LLVM_RUNTIME_DLL)
        add_custom_command(TARGET test_ae_ir POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${AE_LLVM_RUNTIME_DLL}"
                "$<TARGET_FILE_DIR:test_ae_ir>"
            COMMENT "Copying LLVM-C.dll for test_ae_ir"
        )
    endif()
    add_test(NAME ae_ir_unit COMMAND test_ae_ir)

    # IR-ABI-02: real host C compiler bidirectional ABI interop test
    add_executable(gen_ir_abi_obj
        tests/gen_ir_abi_obj.c
    )
    target_link_libraries(gen_ir_abi_obj
        PRIVATE
            ae_ir
            ae_semantic
            ae_project
            ae_syntax
            ae_common
            ae_build_options
    )
    target_include_directories(gen_ir_abi_obj
        PRIVATE
            "${CMAKE_SOURCE_DIR}/tests"
    )
    target_compile_definitions(gen_ir_abi_obj
        PRIVATE
            AE_CORE_LIB_DIR="${_ae_core_dir}"
            AE_RUNTIME_LIB_DIR="${_ae_runtime_dir}"
    )
    if(AE_LLVM_RUNTIME_DLL)
        add_custom_command(TARGET gen_ir_abi_obj POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${AE_LLVM_RUNTIME_DLL}"
                "$<TARGET_FILE_DIR:gen_ir_abi_obj>"
            COMMENT "Copying LLVM-C.dll for gen_ir_abi_obj"
        )
    endif()

    file(GLOB_RECURSE _ae_core_sources CONFIGURE_DEPENDS
        "${CMAKE_SOURCE_DIR}/../core/project.ae.toml"
        "${CMAKE_SOURCE_DIR}/../core/src/*.ae"
    )
    set(_ae_abi_obj "${CMAKE_CURRENT_BINARY_DIR}/ae_abi_interop${CMAKE_C_OUTPUT_EXTENSION}")
    add_custom_command(
        OUTPUT "${_ae_abi_obj}"
        COMMAND $<TARGET_FILE:gen_ir_abi_obj> "${_ae_abi_obj}"
        DEPENDS gen_ir_abi_obj ${_ae_core_sources}
        COMMENT "Generating aelang native object for C ABI interop test"
        VERBATIM
    )

    add_executable(test_ae_ir_abi
        tests/c_abi_interop.c
        "${_ae_abi_obj}"
    )
    target_link_libraries(test_ae_ir_abi
        PRIVATE
            ae_unity
            ae_build_options
    )
    if(UNIX AND NOT APPLE)
        target_link_libraries(test_ae_ir_abi PRIVATE m)
    endif()
    add_test(NAME ae_ir_abi_interop COMMAND test_ae_ir_abi)
endif()
