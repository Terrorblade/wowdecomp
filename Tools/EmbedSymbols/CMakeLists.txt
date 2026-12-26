add_executable(EmbedSymbols main.cpp)

target_include_directories(EmbedSymbols
    PRIVATE
        ${CMAKE_SOURCE_DIR}
)

target_link_libraries(EmbedSymbols
    PRIVATE
        dbghelp
        zlib
)
