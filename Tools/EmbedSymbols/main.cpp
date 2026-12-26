#include <windows.h>
#include <dbghelp.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "ThirdParty/zlib/zlib.h"
#include "Engine/Source/Storm/Source/EmbeddedSymbols.h"

#define SYMTAG_FUNCTION 5
#define SYMTAG_PUBLICSYMBOL 10
#define MAX_SYMBOL_NAME 255

struct Symbol {
    uint32_t rva;
    uint32_t size;
    bool function;
    std::string name;
};

struct CodeRange {
    uint32_t start;
    uint32_t end;
};

struct CollectContext {
    uint64_t base;
    std::vector<Symbol>* symbols;
};

static bool ReadFileBytes(const char* path, std::vector<uint8_t>& bytes) {
    FILE* file = fopen(path, "rb");

    if (!file) {
        return false;
    }

    fseek(file, 0, SEEK_END);
    long size = ftell(file);
    fseek(file, 0, SEEK_SET);
    bytes.resize(size > 0 ? static_cast<size_t>(size) : 0);
    bool ok = size > 0 && fread(bytes.data(), 1, bytes.size(), file) == bytes.size();
    fclose(file);

    return ok;
}

static const IMAGE_NT_HEADERS64* GetNtHeaders(const std::vector<uint8_t>& image) {
    if (image.size() < sizeof(IMAGE_DOS_HEADER)) {
        return nullptr;
    }

    const IMAGE_DOS_HEADER* dosHeader = reinterpret_cast<const IMAGE_DOS_HEADER*>(image.data());

    if (dosHeader->e_magic != IMAGE_DOS_SIGNATURE || dosHeader->e_lfanew <= 0 || static_cast<size_t>(dosHeader->e_lfanew) + sizeof(IMAGE_NT_HEADERS64) > image.size()) {
        return nullptr;
    }

    const IMAGE_NT_HEADERS64* ntHeaders = reinterpret_cast<const IMAGE_NT_HEADERS64*>(image.data() + dosHeader->e_lfanew);

    if (ntHeaders->Signature != IMAGE_NT_SIGNATURE || ntHeaders->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
        return nullptr;
    }

    return ntHeaders;
}

static size_t StripExistingTable(std::vector<uint8_t>& image) {
    if (image.size() < sizeof(EmbeddedSymbolsTrailer)) {
        return image.size();
    }

    const EmbeddedSymbolsTrailer* trailer = reinterpret_cast<const EmbeddedSymbolsTrailer*>(image.data() + image.size() - sizeof(EmbeddedSymbolsTrailer));

    if (memcmp(trailer->magic, EMBEDDED_SYMBOLS_TRAILER_MAGIC, sizeof(trailer->magic)) || static_cast<uint64_t>(trailer->offset) + trailer->size + sizeof(EmbeddedSymbolsTrailer) != image.size()) {
        return image.size();
    }

    return trailer->offset;
}

static BOOL CALLBACK CollectSymbol(PSYMBOL_INFO info, ULONG, PVOID param) {
    CollectContext* context = static_cast<CollectContext*>(param);

    if ((info->Tag != SYMTAG_FUNCTION && info->Tag != SYMTAG_PUBLICSYMBOL) || info->Address < context->base || info->Address - context->base > 0xFFFFFFFFull) {
        return TRUE;
    }

    Symbol symbol;
    symbol.rva = static_cast<uint32_t>(info->Address - context->base);
    symbol.size = info->Size;
    symbol.function = info->Tag == SYMTAG_FUNCTION;
    symbol.name.assign(info->Name, strnlen(info->Name, info->NameLen ? info->NameLen : MAX_SYM_NAME));

    if (symbol.name.size() > MAX_SYMBOL_NAME) {
        symbol.name.resize(MAX_SYMBOL_NAME);
    }

    if (!symbol.name.empty()) {
        context->symbols->push_back(std::move(symbol));
    }

    return TRUE;
}

static bool InCode(const std::vector<CodeRange>& code, uint32_t rva) {
    for (const CodeRange& range : code) {
        if (rva >= range.start && rva < range.end) {
            return true;
        }
    }

    return false;
}

static uint32_t CodeEnd(const std::vector<CodeRange>& code, uint32_t rva) {
    for (const CodeRange& range : code) {
        if (rva >= range.start && rva < range.end) {
            return range.end;
        }
    }

    return rva;
}

int main(int argc, char** argv) {
    if (argc != 3) {
        fprintf(stderr, "usage: EmbedSymbols <exe> <pdb>\n");
        return 1;
    }

    const char* exePath = argv[1];
    const char* pdbPath = argv[2];

    if (GetFileAttributesA(pdbPath) == INVALID_FILE_ATTRIBUTES) {
        printf("EmbedSymbols: no PDB at %s, crash logs from this build will have no function names\n", pdbPath);
        return 0;
    }

    std::vector<uint8_t> image;

    if (!ReadFileBytes(exePath, image)) {
        fprintf(stderr, "EmbedSymbols: cannot read %s\n", exePath);
        return 1;
    }

    image.resize(StripExistingTable(image));
    const IMAGE_NT_HEADERS64* ntHeaders = GetNtHeaders(image);

    if (!ntHeaders) {
        fprintf(stderr, "EmbedSymbols: %s is not a 64-bit PE image\n", exePath);
        return 1;
    }

    uint32_t timeDateStamp = ntHeaders->FileHeader.TimeDateStamp;
    uint32_t sizeOfImage = ntHeaders->OptionalHeader.SizeOfImage;
    uint64_t imageBase = ntHeaders->OptionalHeader.ImageBase;
    std::vector<CodeRange> code;
    const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(ntHeaders);

    for (uint32_t i = 0; i < ntHeaders->FileHeader.NumberOfSections; ++i, ++section) {
        if (section->Characteristics & IMAGE_SCN_MEM_EXECUTE) {
            uint32_t size = section->Misc.VirtualSize > section->SizeOfRawData ? section->Misc.VirtualSize : section->SizeOfRawData;
            code.push_back({ section->VirtualAddress, section->VirtualAddress + size });
        }
    }

    char searchPath[MAX_PATH];
    strncpy_s(searchPath, pdbPath, _TRUNCATE);
    char* slash = strrchr(searchPath, '\\');
    char* forward = strrchr(searchPath, '/');
    slash = slash > forward ? slash : forward;

    if (slash) {
        *slash = 0;
    } else {
        strcpy_s(searchPath, ".");
    }

    HANDLE process = reinterpret_cast<HANDLE>(static_cast<uintptr_t>(0x5EED));
    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_FAIL_CRITICAL_ERRORS | SYMOPT_NO_PROMPTS);

    if (!SymInitialize(process, searchPath, FALSE)) {
        fprintf(stderr, "EmbedSymbols: SymInitialize failed, error %lu\n", GetLastError());
        return 1;
    }

    DWORD64 base = SymLoadModuleEx(process, nullptr, exePath, nullptr, imageBase, sizeOfImage, nullptr, 0);
    IMAGEHLP_MODULE64 module = {};
    module.SizeOfStruct = sizeof(module);

    if (!base || !SymGetModuleInfo64(process, base, &module) || module.SymType != SymPdb) {
        fprintf(stderr, "EmbedSymbols: could not load a matching PDB for %s from %s, error %lu\n", exePath, searchPath, GetLastError());
        SymCleanup(process);
        return 1;
    }

    std::vector<Symbol> symbols;
    CollectContext context = { base, &symbols };
    SymEnumSymbols(process, base, "*", CollectSymbol, &context);
    SymCleanup(process);

    symbols.erase(std::remove_if(symbols.begin(), symbols.end(), [&](const Symbol& symbol) { return !InCode(code, symbol.rva); }), symbols.end());
    std::sort(symbols.begin(), symbols.end(), [](const Symbol& a, const Symbol& b) {
        if (a.rva != b.rva) {
            return a.rva < b.rva;
        }

        if (a.function != b.function) {
            return a.function;
        }

        return a.name < b.name;
    });
    symbols.erase(std::unique(symbols.begin(), symbols.end(), [](const Symbol& a, const Symbol& b) { return a.rva == b.rva; }), symbols.end());

    for (size_t i = 0; i < symbols.size(); ++i) {
        uint32_t next = i + 1 < symbols.size() ? symbols[i + 1].rva : CodeEnd(code, symbols[i].rva);

        if (!symbols[i].size || symbols[i].rva + symbols[i].size > next) {
            symbols[i].size = next - symbols[i].rva;
        }
    }

    symbols.erase(std::remove_if(symbols.begin(), symbols.end(), [](const Symbol& symbol) { return !symbol.size; }), symbols.end());

    std::vector<EmbeddedSymbolsEntry> entries;
    std::string names;
    entries.reserve(symbols.size());

    for (const Symbol& symbol : symbols) {
        entries.push_back({ symbol.rva, symbol.size, static_cast<uint32_t>(names.size()) });
        names.append(symbol.name);
        names.push_back(0);
    }

    std::vector<uint8_t> raw(entries.size() * sizeof(EmbeddedSymbolsEntry) + names.size());

    if (!entries.empty()) {
        memcpy(raw.data(), entries.data(), entries.size() * sizeof(EmbeddedSymbolsEntry));
    }

    memcpy(raw.data() + entries.size() * sizeof(EmbeddedSymbolsEntry), names.data(), names.size());
    uLongf compressedSize = compressBound(static_cast<uLong>(raw.size()));
    std::vector<uint8_t> compressed(compressedSize);

    if (compress2(compressed.data(), &compressedSize, raw.data(), static_cast<uLong>(raw.size()), Z_BEST_COMPRESSION) != Z_OK) {
        fprintf(stderr, "EmbedSymbols: compression failed\n");
        return 1;
    }

    compressed.resize(compressedSize);

    EmbeddedSymbolsHeader header = {};
    memcpy(header.magic, EMBEDDED_SYMBOLS_MAGIC, sizeof(header.magic));
    header.timeDateStamp = timeDateStamp;
    header.sizeOfImage = sizeOfImage;
    header.count = static_cast<uint32_t>(entries.size());
    header.namesSize = static_cast<uint32_t>(names.size());

    EmbeddedSymbolsTrailer trailer = {};
    trailer.offset = static_cast<uint32_t>(image.size());
    trailer.size = static_cast<uint32_t>(sizeof(header) + compressed.size());
    memcpy(trailer.magic, EMBEDDED_SYMBOLS_TRAILER_MAGIC, sizeof(trailer.magic));

    std::string tempPath = std::string(exePath) + ".symtmp";
    FILE* out = fopen(tempPath.c_str(), "wb");

    if (!out) {
        fprintf(stderr, "EmbedSymbols: cannot write %s\n", tempPath.c_str());
        return 1;
    }

    bool ok = fwrite(image.data(), 1, image.size(), out) == image.size()
        && fwrite(&header, sizeof(header), 1, out) == 1
        && fwrite(compressed.data(), 1, compressed.size(), out) == compressed.size()
        && fwrite(&trailer, sizeof(trailer), 1, out) == 1;
    ok = fclose(out) == 0 && ok;

    if (!ok || !MoveFileExA(tempPath.c_str(), exePath, MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileA(tempPath.c_str());
        fprintf(stderr, "EmbedSymbols: failed to update %s\n", exePath);
        return 1;
    }

    printf("EmbedSymbols: %u functions, %u KB appended to %s\n", header.count, trailer.size / 1024, exePath);
    return 0;
}
