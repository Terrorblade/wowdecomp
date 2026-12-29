if (WOWDECOMP_PLATFORM_POSIX)
    # Linked straight into the client against the system xvidcore (Debian: libxvidcore-dev); no DLL on Linux.
    find_path(XVIDCORE_INCLUDE_DIR xvid.h)
    find_library(XVIDCORE_LIBRARY NAMES xvidcore)

    if (NOT XVIDCORE_INCLUDE_DIR OR NOT XVIDCORE_LIBRARY)
        message(FATAL_ERROR "XvidDecoder: xvidcore not found. Install it (Debian: sudo apt-get install libxvidcore-dev).")
    endif ()

    add_library(XvidDecoder STATIC
        XvidDecoder.cpp
    )

    target_include_directories(XvidDecoder
        PRIVATE
            ${CMAKE_SOURCE_DIR}
            ${XVIDCORE_INCLUDE_DIR}
    )

    target_link_libraries(XvidDecoder
        PRIVATE
            ${XVIDCORE_LIBRARY}
    )

    return()
endif ()

add_library(XvidDecoder SHARED
    XvidDecoder.cpp
    XvidDecoder.def
)

set_target_properties(XvidDecoder PROPERTIES
    OUTPUT_NAME XvidDecoder
    RUNTIME_OUTPUT_DIRECTORY ${WOWDECOMP_WIN_BIN_DIR}
)

foreach (config ${CMAKE_CONFIGURATION_TYPES} ${CMAKE_BUILD_TYPE})
    string(TOUPPER ${config} config)
    set_target_properties(XvidDecoder PROPERTIES RUNTIME_OUTPUT_DIRECTORY_${config} ${WOWDECOMP_WIN_BIN_DIR})
endforeach ()

target_include_directories(XvidDecoder
    PRIVATE
        ${CMAKE_SOURCE_DIR}
        ${CMAKE_SOURCE_DIR}/ThirdParty/xvidcore/include
)

target_link_libraries(XvidDecoder
    PRIVATE
        ${CMAKE_SOURCE_DIR}/ThirdParty/xvidcore/lib/x64/libxvidcore.lib
)

# The prebuilt libxvidcore.lib asks for MSVCRT, so this DLL stays on the release DLL runtime. It imports no MSVCP140.
set_property(TARGET XvidDecoder PROPERTY MSVC_RUNTIME_LIBRARY MultiThreadedDLL)
