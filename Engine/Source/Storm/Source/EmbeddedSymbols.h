#ifndef ENGINE_SOURCE_STORM_SOURCE_EMBEDDEDSYMBOLS_H
#define ENGINE_SOURCE_STORM_SOURCE_EMBEDDEDSYMBOLS_H

#include <cstdint>

#define EMBEDDED_SYMBOLS_MAGIC "HOTSYM1"
#define EMBEDDED_SYMBOLS_TRAILER_MAGIC "HOTSYMT"

// Tools/EmbedSymbols appends this, then the zlib-compressed entries and names, then the trailer to the exe file.
struct EmbeddedSymbolsHeader {
    /* 0000 */ char magic[8];
    /* 0008 */ uint32_t timeDateStamp;
    /* 000C */ uint32_t sizeOfImage;
    /* 0010 */ uint32_t count;
    /* 0014 */ uint32_t namesSize;
};

struct EmbeddedSymbolsEntry {
    /* 0000 */ uint32_t rva;
    /* 0004 */ uint32_t size;
    /* 0008 */ uint32_t name;
};

struct EmbeddedSymbolsTrailer {
    /* 0000 */ uint32_t offset;
    /* 0004 */ uint32_t size;
    /* 0008 */ char magic[8];
};

int32_t EmbeddedSymbolLookup(uintptr_t address, char* name, uint32_t nameSize, uint32_t* displacement);

#endif
