file(GLOB CLIENT_SOURCES CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/WoW/Source/*.cpp")
wowdecomp_filter_platform_sources(CLIENT_SOURCES)

file(GLOB CLIENT_PLATFORM_SOURCES CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/WoW/Source/Win64/*.cpp")
set(WOWCLIENT_OUTPUT_NAME WowClient64)

set(WOWCLIENT_OUTPUT_OVERRIDE "" CACHE STRING "WowClient executable name instead of WowClient64 (re/tools/build sets Waystone / WaystoneDev)")
if (WOWCLIENT_OUTPUT_OVERRIDE)
    set(WOWCLIENT_OUTPUT_NAME ${WOWCLIENT_OUTPUT_OVERRIDE})
endif ()

option(WOWCLIENT_CRASH_LOG "Crash logger with console window and WowClient_crash.log (re/tools/build release mode turns it off)" ON)
option(WOWCLIENT_CONSOLE "Crash logger also opens a console window" OFF)
option(WOWCLIENT_FREEZE_DETECTOR "Force a crash on the main thread when it stops pumping messages for WOWCLIENT_FREEZE_SECONDS (default 10, 0 disables)" ON)
if (WOWDECOMP_ASAN)
    # ASan commits its shadow memory from an access violation handler, which both of these would log or trap first.
    set(WOWCLIENT_CRASH_LOG OFF)
    set(WOWCLIENT_FREEZE_DETECTOR OFF)
endif ()
set(CLIENT_TOOL_SOURCES "")
if (WOWCLIENT_CRASH_LOG)
    list(APPEND CLIENT_TOOL_SOURCES crash_log.cpp)
endif ()
if (WOWCLIENT_FREEZE_DETECTOR)
    list(APPEND CLIENT_TOOL_SOURCES freeze_detector.cpp)
endif ()

add_executable(WowClient WIN32 ${CLIENT_SOURCES} ${CLIENT_PLATFORM_SOURCES} ${CLIENT_TOOL_SOURCES})

set_target_properties(WowClient PROPERTIES
    OUTPUT_NAME ${WOWCLIENT_OUTPUT_NAME}
    RUNTIME_OUTPUT_DIRECTORY ${WOWDECOMP_WIN_BIN_DIR}
)

foreach (config ${CMAKE_CONFIGURATION_TYPES} ${CMAKE_BUILD_TYPE})
    string(TOUPPER ${config} config)
    set_target_properties(WowClient PROPERTIES RUNTIME_OUTPUT_DIRECTORY_${config} ${WOWDECOMP_WIN_BIN_DIR})
endforeach ()

target_include_directories(WowClient
    PRIVATE
        ${CMAKE_SOURCE_DIR}
)

target_link_options(WowClient PRIVATE "/INCREMENTAL:NO" "/ENTRY:start")
wowdecomp_embed_symbols(WowClient)

if (WOWCLIENT_CONSOLE)
    target_compile_definitions(WowClient PRIVATE WOWCLIENT_CONSOLE)
endif ()

if (WOWCLIENT_CRASH_LOG)
    target_compile_definitions(WowClient PRIVATE WOWCLIENT_CRASH_LOG)
endif ()

target_link_libraries(WowClient
    PRIVATE
        BLPFile
        Base
        BlizzardCore
        ComSat
        ConsoleBase
        Event
        FFX
        Frame
        FrameScript
        lua
        FrameXML
        Gx
        Gxu
        Images
        Model2
        Os
        Scrn
        Services
        ShaderEffect
        Tempest
        SoundEngine
        SteelseriesMouse
        Storm
        WoWCommon
        Console
        ConsoleDevice
        DB
        Game
        Glue
        Magic
        Minigame
        Net
        Object
        ObjectAlloc
        ObjectMgrClient
        SoundInterface
        UIUtil
        Ui
        WorldClient
        LiquidSystem
        WowServices
        WowSvcs
        HoT
        Controller
        dbghelp
)
