# Keep shared notices, PEAK files and manifests. Select the other SDK DLLs by architecture.
file(COPY "${source}/" DESTINATION "${destination}"
    REGEX "/(tosun|vector)/(x64|x86)$" EXCLUDE)
foreach(vendor IN ITEMS tosun vector)
    foreach(dll IN LISTS ${vendor}_files)
        get_filename_component(name "${dll}" NAME)
        configure_file("${dll}" "${destination}/${vendor}/${arch}/${name}" COPYONLY)
    endforeach()
endforeach()

# A clean checkout may source TSMaster directly from the installed SDK.
if(tosun_files AND NOT EXISTS "${source}/tosun/TSMaster_license_cn.txt")
    list(GET tosun_files 0 dll)
    get_filename_component(bin "${dll}" DIRECTORY)
    set(terms "${bin}/../Data/Resources/TSMaster_license_cn.txt")
    if(EXISTS "${terms}")
        configure_file("${terms}" "${destination}/tosun/TSMaster_license_cn.txt" COPYONLY)
    endif()
endif()
