#include <cstdint>
#include <cstring>
#include <windows.h>
#include "ThirdParty/zlib/zlib.h"
#include "Engine/Source/Storm/Source/EmbeddedSymbols.h"

static volatile LONG s_state;
static EmbeddedSymbolsHeader s_header;
static const EmbeddedSymbolsEntry* s_entries;
static const char* s_names;

static voidpf sZlibAlloc(voidpf, uInt items, uInt size) {
    return VirtualAlloc(nullptr, static_cast<SIZE_T>(items) * size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
}

static void sZlibFree(voidpf, voidpf address) {
    VirtualFree(address, 0, MEM_RELEASE);
}

static uint8_t* sInflate(const uint8_t* source, uint32_t sourceSize, uint32_t rawSize) {
    uint8_t* raw = static_cast<uint8_t*>(VirtualAlloc(nullptr, rawSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));

    if (!raw) {
        return nullptr;
    }

    z_stream stream;
    memset(&stream, 0, sizeof(stream));
    stream.zalloc = sZlibAlloc;
    stream.zfree = sZlibFree;
    stream.next_in = const_cast<Bytef*>(source);
    stream.avail_in = sourceSize;
    stream.next_out = raw;
    stream.avail_out = rawSize;

    if (inflateInit(&stream) != Z_OK) {
        VirtualFree(raw, 0, MEM_RELEASE);
        return nullptr;
    }

    int result = inflate(&stream, Z_FINISH);
    uLong produced = stream.total_out;
    inflateEnd(&stream);

    if (result != Z_STREAM_END || produced != rawSize) {
        VirtualFree(raw, 0, MEM_RELEASE);
        return nullptr;
    }

    return raw;
}

static bool sLoadEmbeddedSymbols() {
    const IMAGE_DOS_HEADER* dosHeader = reinterpret_cast<const IMAGE_DOS_HEADER*>(GetModuleHandleW(nullptr));

    if (!dosHeader || dosHeader->e_magic != IMAGE_DOS_SIGNATURE) {
        return false;
    }

    const IMAGE_NT_HEADERS* ntHeaders = reinterpret_cast<const IMAGE_NT_HEADERS*>(reinterpret_cast<const uint8_t*>(dosHeader) + dosHeader->e_lfanew);

    if (ntHeaders->Signature != IMAGE_NT_SIGNATURE) {
        return false;
    }

    wchar_t path[MAX_PATH * 4];
    DWORD length = GetModuleFileNameW(nullptr, path, MAX_PATH * 4);

    if (!length || length >= MAX_PATH * 4) {
        return false;
    }

    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);

    if (file == INVALID_HANDLE_VALUE) {
        return false;
    }

    LARGE_INTEGER fileSize;
    HANDLE mapping = nullptr;

    if (GetFileSizeEx(file, &fileSize) && fileSize.QuadPart > static_cast<LONGLONG>(sizeof(EmbeddedSymbolsTrailer)) && fileSize.QuadPart < 0x80000000LL) {
        mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
    }

    CloseHandle(file);

    if (!mapping) {
        return false;
    }

    const uint8_t* view = static_cast<const uint8_t*>(MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0));
    CloseHandle(mapping);

    if (!view) {
        return false;
    }

    uint32_t viewSize = static_cast<uint32_t>(fileSize.QuadPart);
    const EmbeddedSymbolsTrailer* trailer = reinterpret_cast<const EmbeddedSymbolsTrailer*>(view + viewSize - sizeof(EmbeddedSymbolsTrailer));
    const EmbeddedSymbolsHeader* header = reinterpret_cast<const EmbeddedSymbolsHeader*>(view + trailer->offset);
    uint8_t* raw = nullptr;

    if (!memcmp(trailer->magic, EMBEDDED_SYMBOLS_TRAILER_MAGIC, sizeof(trailer->magic))
        && trailer->size > sizeof(EmbeddedSymbolsHeader)
        && trailer->offset <= viewSize - sizeof(EmbeddedSymbolsTrailer)
        && trailer->size <= viewSize - sizeof(EmbeddedSymbolsTrailer) - trailer->offset
        && !memcmp(header->magic, EMBEDDED_SYMBOLS_MAGIC, sizeof(header->magic))
        && header->timeDateStamp == ntHeaders->FileHeader.TimeDateStamp
        && header->sizeOfImage == ntHeaders->OptionalHeader.SizeOfImage
        && header->count && header->count < 0x01000000
        && header->namesSize && header->namesSize < 0x10000000) {
        s_header = *header;
        raw = sInflate(reinterpret_cast<const uint8_t*>(header + 1), trailer->size - sizeof(EmbeddedSymbolsHeader), header->count * sizeof(EmbeddedSymbolsEntry) + header->namesSize);
    }

    UnmapViewOfFile(view);

    if (!raw) {
        return false;
    }

    s_entries = reinterpret_cast<const EmbeddedSymbolsEntry*>(raw);
    s_names = reinterpret_cast<const char*>(s_entries + s_header.count);

    return true;
}

int32_t EmbeddedSymbolLookup(uintptr_t address, char* name, uint32_t nameSize, uint32_t* displacement) {
    if (!name || !nameSize) {
        return 0;
    }

    LONG state = InterlockedCompareExchange(&s_state, 1, 0);

    if (state == 0) {
        state = sLoadEmbeddedSymbols() ? 2 : 3;
        InterlockedExchange(&s_state, state);
    }

    if (state != 2) {
        return 0;
    }

    uintptr_t base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));

    if (address < base || address - base >= s_header.sizeOfImage) {
        return 0;
    }

    uint32_t rva = static_cast<uint32_t>(address - base);
    uint32_t low = 0;
    uint32_t high = s_header.count;

    while (low < high) {
        uint32_t middle = low + (high - low) / 2;

        if (s_entries[middle].rva <= rva) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }

    if (!low) {
        return 0;
    }

    const EmbeddedSymbolsEntry* entry = &s_entries[low - 1];

    if (rva - entry->rva >= entry->size || entry->name >= s_header.namesSize) {
        return 0;
    }

    const char* source = s_names + entry->name;
    uint32_t available = s_header.namesSize - entry->name;
    uint32_t i = 0;

    for (; i + 1 < nameSize && i < available && source[i]; ++i) {
        name[i] = source[i];
    }

    name[i] = 0;

    if (displacement) {
        *displacement = rva - entry->rva;
    }

    return 1;
}
