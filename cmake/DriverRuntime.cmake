# Application-side vendor API DLLs, not Windows kernel/device drivers.
set(HOST_DRIVER_SOURCE_DIR "${CMAKE_SOURCE_DIR}/driver")
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(HOST_DRIVER_ARCH x64)
else()
    set(HOST_DRIVER_ARCH x86)
endif()
foreach(bus CAN LIN)
    if(bus STREQUAL "CAN")
        set(name PCANBasic.dll)
    else()
        set(name PLinApi.dll)
    endif()
    set(runtime "${HOST_DRIVER_SOURCE_DIR}/peak/${HOST_DRIVER_ARCH}/${name}")
    if(NOT EXISTS "${runtime}")
        set(runtime "${CMAKE_SOURCE_DIR}/resource/dll/${bus}/${HOST_DRIVER_ARCH}/${name}")
    endif()
    if(NOT EXISTS "${runtime}")
        message(FATAL_ERROR "Missing ${HOST_DRIVER_ARCH} PEAK runtime: ${name}")
    endif()
    list(APPEND HOST_PEAK_RUNTIME_FILES "${runtime}")
endforeach()
if(HOST_DRIVER_ARCH STREQUAL "x64")
    set(tsmaster_bin bin64)
    set(vector_xl_dll vxlapi64.dll)
else()
    set(tsmaster_bin bin)
    set(vector_xl_dll vxlapi.dll)
endif()
set(vendor_program_files "$ENV{ProgramFiles\(x86\)}")
if(NOT vendor_program_files)
    set(vendor_program_files "$ENV{ProgramFiles}")
endif()
file(TO_CMAKE_PATH "${vendor_program_files}" vendor_program_files)
set(TOSUN_RUNTIME_DIR "${vendor_program_files}/TOSUN/TSMaster/${tsmaster_bin}"
    CACHE PATH "Directory with TSMaster DLLs for the target architecture")
set(VECTOR_XL_RUNTIME_DIR "${vendor_program_files}/Vector Platform Manager/VtpDrivers/Common"
    CACHE PATH "Directory with the installed Vector XL Driver Library")

# Resolve each vendor as a set so different releases cannot be mixed.
function(resolve_driver_files output vendor installed_dir)
    list(LENGTH ARGN required_count)
    foreach(folder IN ITEMS "${HOST_DRIVER_SOURCE_DIR}/${vendor}/${HOST_DRIVER_ARCH}" "${installed_dir}")
        set(paths "")
        foreach(name IN LISTS ARGN)
            list(APPEND paths "${folder}/${name}")
        endforeach()
        file(GLOB found LIST_DIRECTORIES FALSE CONFIGURE_DEPENDS ${paths})
        list(LENGTH found count)
        if(count EQUAL required_count)
            set(${output} "${found}" PARENT_SCOPE)
            message(STATUS "${vendor} ${HOST_DRIVER_ARCH} runtime: ${folder}")
            return()
        elseif(count GREATER 0)
            message(WARNING "Incomplete ${vendor} runtime in ${folder}: found ${count} of ${required_count} DLLs")
        endif()
    endforeach()
    set(${output} "" PARENT_SCOPE)
    message(WARNING "Optional ${vendor} ${HOST_DRIVER_ARCH} runtime unavailable; supply ${ARGN}")
endfunction()
resolve_driver_files(HOST_TOSUN_RUNTIME_FILES tosun "${TOSUN_RUNTIME_DIR}" ${HOST_TOSUN_RUNTIME_NAMES})
resolve_driver_files(HOST_VECTOR_RUNTIME_FILES vector "${VECTOR_XL_RUNTIME_DIR}" "${vector_xl_dll}")

set_property(GLOBAL PROPERTY HOST_DRIVER_SOURCE_DIR "${HOST_DRIVER_SOURCE_DIR}")
function(driver_deploy target)
    # All tests share one destination. One always-run dependency per directory
    # avoids parallel copies, and refreshes DLL-only changes without relinking.
    get_target_property(output_dir ${target} RUNTIME_OUTPUT_DIRECTORY)
    if(NOT output_dir)
        get_target_property(output_dir ${target} BINARY_DIR)
    endif()
    if(CMAKE_CONFIGURATION_TYPES AND NOT output_dir MATCHES "\\$<")
        string(APPEND output_dir "/$<CONFIG>")
    endif()
    string(MD5 directory_id "${output_dir}")
    set(deploy_target "driver_runtime_${directory_id}")
    if(NOT TARGET ${deploy_target})
        get_property(driver_source GLOBAL PROPERTY HOST_DRIVER_SOURCE_DIR)
        add_custom_target(${deploy_target}
            COMMAND ${CMAKE_COMMAND} -E make_directory "${output_dir}/driver"
            COMMAND ${CMAKE_COMMAND}
                "-Dsource=${driver_source}" "-Ddestination=${output_dir}/driver" "-Darch=${HOST_DRIVER_ARCH}"
                "-Dtosun_files=${HOST_TOSUN_RUNTIME_FILES}" "-Dvector_files=${HOST_VECTOR_RUNTIME_FILES}"
                -P "${CMAKE_SOURCE_DIR}/cmake/CopyVendorRuntime.cmake"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${output_dir}/driver/peak/${HOST_DRIVER_ARCH}"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${HOST_PEAK_RUNTIME_FILES} "${output_dir}/driver/peak/${HOST_DRIVER_ARCH}"
            DEPENDS ${HOST_TOSUN_RUNTIME_FILES} ${HOST_VECTOR_RUNTIME_FILES}
            COMMENT "Copying packaged device API runtimes into driver/"
            VERBATIM)
    endif()
    add_dependencies(${target} ${deploy_target})
endfunction()
