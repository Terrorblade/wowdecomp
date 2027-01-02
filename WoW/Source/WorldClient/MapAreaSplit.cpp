#include "WoW/Source/WorldClient/MapAreaSplit.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <unordered_map>
#include "Engine/Source/Base/Handle.h"
#include "Engine/Source/BlizzardCore/SFile2-Core.h"
#include "Engine/Source/Services/AsyncFile.h"
#include "Engine/Source/Storm/H/storm.h"
#include "HoT/Core/Log.h"
#include "HoT/Models/FileDataId.h"
#include "WoW/Source/DB/DBClient/DBClient.h"
#include "WoW/Source/DB/Rec/LiquidTypeRec.h"
#include "WoW/Source/LiquidSystem/Liquid.h"
#include "WoW/Source/WorldClient/Map.h"
#include "WoW/Source/WorldClient/MapChunk.h"
#include "WoW/Source/WorldClient/MapRenderChunk.h"
#include "WoW/Source/WorldClient/Types.h"

namespace {

constexpr uint32_t CHUNK_HEADER_SIZE = offsetof(SIffChunk, m_data);
constexpr size_t PATH_SIZE = 260;
constexpr uint32_t VERTEX_COUNT = 145;
constexpr uint32_t NORMAL_SIZE = 435;
constexpr uint32_t NORMAL_PAD = 13;
constexpr uint32_t LAYER_LIMIT = 4;
constexpr uint32_t SHADOW_MAP_SIZE = 512;
constexpr uint32_t ALPHA_ROW_SIZE = 64;
constexpr uint32_t ALPHA_MAP_SIZE = 4096;
constexpr uint32_t ALPHA_MAP_SIZE_4BIT = 2048;
constexpr uint32_t FLYING_BBOX_SIZE = 36;
constexpr uint32_t TEXTURE_PARAMS_SIZE = 16;
constexpr uint16_t DOODAD_FLAG_FILE_DATA_ID = 0x40;
constexpr uint16_t MAPOBJ_FLAG_FILE_DATA_ID = 0x8;
constexpr uint32_t INVALID_NAME = 0xFFFFFFFF;
constexpr uint32_t LIQUID_ATTRIBUTES_SIZE = 16;
constexpr uint16_t LIQUID_TYPE_WATER = 1;
constexpr uint16_t LIQUID_TYPE_MAGMA = 3;
constexpr uint32_t LIQUID_FLAGS = SMChunk::LIQUID_WATER | SMChunk::LIQUID_OCEAN | SMChunk::LIQUID_MAGMA | SMChunk::LIQUID_SLIME;

struct FlatChunk {
    SIffChunk m_chunk;
    SMChunk m_header;
};

SMAreaHeader s_emptyAreaHeader;
float s_flatHeights[VERTEX_COUNT];
int8_t s_flatNormals[VERTEX_COUNT * 3 + NORMAL_PAD];
uint8_t s_flatChunkStorage[CHUNK_HEADER_SIZE + sizeof(SMChunk)];

uint32_t ReadU32(const uint8_t* p) {
    uint32_t value;
    memcpy(&value, p, sizeof(value));
    return value;
}

bool LooksLikeSubChunk(const uint8_t* p) {
    return (ReadU32(p) >> 16) == 0x4D43;
}

// Visits every chunk that fits, resyncing past the 13 pad bytes some files leave after a 435 byte MCNR.
template <typename Visit>
void WalkChunks(uint8_t* begin, uint32_t size, Visit&& visit) {
    uint32_t offset = 0;

    while (size >= CHUNK_HEADER_SIZE && offset <= size - CHUNK_HEADER_SIZE) {
        uint32_t token = ReadU32(begin + offset);
        uint32_t chunkSize = ReadU32(begin + offset + 4);

        if (chunkSize > size - offset - CHUNK_HEADER_SIZE) {
            break;
        }

        visit(token, begin + offset, chunkSize);

        uint32_t next = offset + CHUNK_HEADER_SIZE + chunkSize;

        if (token == SIffChunk::TOKEN_MCNR && chunkSize == NORMAL_SIZE && next + NORMAL_PAD + CHUNK_HEADER_SIZE <= size && !LooksLikeSubChunk(begin + next) && LooksLikeSubChunk(begin + next + NORMAL_PAD)) {
            next += NORMAL_PAD;
        }

        offset = next;
    }
}

uint8_t* ChunkData(uint8_t* chunk) {
    return chunk + CHUNK_HEADER_SIZE;
}

SIffChunk* FlatChunkHeader() {
    static bool s_initialized = false;

    if (!s_initialized) {
        s_initialized = true;

        for (uint32_t i = 0; i < VERTEX_COUNT; i++) {
            s_flatNormals[i * 3 + 2] = 127;
        }

        SIffChunk* chunk = reinterpret_cast<SIffChunk*>(s_flatChunkStorage);
        chunk->m_token = SIffChunk::TOKEN_MCNK;
        chunk->m_size = sizeof(SMChunk);
    }

    return reinterpret_cast<SIffChunk*>(s_flatChunkStorage);
}

bool SiblingName(const char* fileName, const char* suffix, char* out, size_t outSize) {
    size_t length = strlen(fileName);

    if (length < 4 || SStrCmpI(fileName + length - 4, ".adt", 4) != 0) {
        return false;
    }

    size_t stem = length - 4;
    size_t suffixLength = strlen(suffix);

    if (stem + suffixLength + 1 > outSize) {
        return false;
    }

    memcpy(out, fileName, stem);
    memcpy(out + stem, suffix, suffixLength + 1);
    return true;
}

uint16_t CollapseHoles(uint64_t holes) {
    uint16_t collapsed = 0;

    for (uint32_t row = 0; row < 4; row++) {
        for (uint32_t col = 0; col < 4; col++) {
            uint64_t mask = (3ull << (row * 16 + col * 2)) | (3ull << (row * 16 + 8 + col * 2));

            if (holes & mask) {
                collapsed |= static_cast<uint16_t>(1u << (row * 4 + col));
            }
        }
    }

    return collapsed;
}

enum ALPHA_CHECK {
    ALPHA_OK,
    ALPHA_SPANS_ROWS,
    ALPHA_TRUNCATED,
};

// The stock decoder works one 64 texel row at a time, so a run that crosses a row would overrun it.
ALPHA_CHECK CheckCompressedAlpha(const uint8_t* src, uint32_t available) {
    uint32_t pos = 0;
    uint32_t texels = 0;
    bool spansRows = false;

    while (texels < ALPHA_MAP_SIZE) {
        if (pos >= available) {
            return ALPHA_TRUNCATED;
        }

        uint8_t header = src[pos++];
        uint32_t run = header & 0x7F;

        if (header & 0x80) {
            if (pos >= available) {
                return ALPHA_TRUNCATED;
            }

            pos++;
        } else {
            if (run > available - pos) {
                return ALPHA_TRUNCATED;
            }

            pos += run;
        }

        if ((texels % ALPHA_ROW_SIZE) + run > ALPHA_ROW_SIZE) {
            spansRows = true;
        }

        texels += run;
    }

    return spansRows ? ALPHA_SPANS_ROWS : ALPHA_OK;
}

void DecodeCompressedAlpha(const uint8_t* src, uint32_t available, uint8_t* dst) {
    uint32_t pos = 0;
    uint32_t texels = 0;

    while (texels < ALPHA_MAP_SIZE && pos < available) {
        uint8_t header = src[pos++];
        uint32_t run = std::min<uint32_t>(header & 0x7F, ALPHA_MAP_SIZE - texels);

        if (header & 0x80) {
            uint8_t value = pos < available ? src[pos++] : 0;
            memset(dst + texels, value, run);
        } else {
            uint32_t copy = std::min(run, available - pos);
            memcpy(dst + texels, src + pos, copy);
            pos += header & 0x7F;
        }

        texels += run;
    }

    if (texels < ALPHA_MAP_SIZE) {
        memset(dst + texels, 0, ALPHA_MAP_SIZE - texels);
    }
}

uint32_t LiquidVertexSize(uint32_t format) {
    switch (format) {
        case LIQUID_VERTEX_HEIGHT_DEPTH:
            return 5;
        case LIQUID_VERTEX_HEIGHT_TEXCOORD:
            return 8;
        case LIQUID_VERTEX_DEPTH_ONLY:
            return 1;
        case LIQUID_VERTEX_HEIGHT_TEXCOORD_DEPTH:
            return 9;
        default:
            return 0;
    }
}

// Newer files store a LiquidObject id where the vertex format was, so the format is read off the data size.
uint32_t InferLiquidVertexFormat(uint32_t span, uint32_t vertexCount) {
    uint32_t perVertex = span / vertexCount;

    if (perVertex >= 9) {
        return LIQUID_VERTEX_HEIGHT_TEXCOORD_DEPTH;
    }

    if (perVertex == 8) {
        return LIQUID_VERTEX_HEIGHT_TEXCOORD;
    }

    if (perVertex >= 5) {
        return LIQUID_VERTEX_HEIGHT_DEPTH;
    }

    return perVertex ? LIQUID_VERTEX_DEPTH_ONLY : 0xFFFF;
}

constexpr uint32_t LIQUID_OBJECT_FIRST_ID = 42;

void NormalizeLiquid(uint8_t* data, uint32_t size) {
    SMLiquidChunkDesc* descs = reinterpret_cast<SMLiquidChunkDesc*>(data);
    std::vector<uint32_t> bounds;
    bounds.push_back(size);

    for (uint32_t i = 0; i < 256; i++) {
        SMLiquidChunkDesc& desc = descs[i];

        if (desc.m_offsetAttributes && (desc.m_offsetAttributes > size || size - desc.m_offsetAttributes < LIQUID_ATTRIBUTES_SIZE)) {
            desc.m_offsetAttributes = 0;
        }

        if (!desc.m_layerCount) {
            continue;
        }

        if (!desc.m_offsetInstances || desc.m_offsetInstances > size || (size - desc.m_offsetInstances) / sizeof(SMLiquidInstance) < desc.m_layerCount) {
            desc.m_layerCount = 0;
            continue;
        }

        bounds.push_back(desc.m_offsetInstances);

        if (desc.m_offsetAttributes) {
            bounds.push_back(desc.m_offsetAttributes);
        }

        SMLiquidInstance* instances = reinterpret_cast<SMLiquidInstance*>(data + desc.m_offsetInstances);

        for (uint32_t j = 0; j < desc.m_layerCount; j++) {
            if (instances[j].m_offsetExistsBitmap) {
                bounds.push_back(instances[j].m_offsetExistsBitmap);
            }

            if (instances[j].m_offsetVertexData) {
                bounds.push_back(instances[j].m_offsetVertexData);
            }
        }
    }

    std::sort(bounds.begin(), bounds.end());

    for (uint32_t i = 0; i < 256; i++) {
        SMLiquidChunkDesc& desc = descs[i];
        SMLiquidInstance* instances = reinterpret_cast<SMLiquidInstance*>(data + desc.m_offsetInstances);

        for (uint32_t j = 0; j < desc.m_layerCount; j++) {
            SMLiquidInstance& instance = instances[j];
            uint32_t vertexCount = (instance.m_width + 1) * (instance.m_height + 1);
            uint32_t format = instance.m_vertexFormat;
            uint32_t liquidObject = instance.m_vertexFormat;

            if (instance.m_offsetVertexData && instance.m_offsetVertexData < size) {
                uint32_t span = *std::upper_bound(bounds.begin(), bounds.end(), instance.m_offsetVertexData) - instance.m_offsetVertexData;
                uint32_t vertexSize = LiquidVertexSize(format);

                if (!vertexSize || span / vertexCount < vertexSize) {
                    format = InferLiquidVertexFormat(span, vertexCount);
                }

                if (format == 0xFFFF) {
                    instance.m_offsetVertexData = 0;
                }
            } else {
                instance.m_offsetVertexData = 0;
            }

            if (!instance.m_offsetVertexData) {
                format = LIQUID_VERTEX_DEPTH_ONLY;
            }

            instance.m_vertexFormat = static_cast<uint16_t>(format);

            uint32_t existsBytes = (instance.m_width * instance.m_height + 7) / 8;

            if (instance.m_offsetExistsBitmap && (instance.m_offsetExistsBitmap > size || size - instance.m_offsetExistsBitmap < existsBytes)) {
                instance.m_offsetExistsBitmap = 0;
            }

            if (!g_liquidTypeDB.GetRecord(instance.m_liquidType)) {
                bool textured = format == LIQUID_VERTEX_HEIGHT_TEXCOORD || format == LIQUID_VERTEX_HEIGHT_TEXCOORD_DEPTH;
                instance.m_liquidType = textured ? LIQUID_TYPE_MAGMA : LIQUID_TYPE_WATER;
            }

            // HoT: retail maps LiquidObject liquids by world position and the stored UVs are only that position rounded to whole
            // repeats, so the stock 3/256 scale stretched 2217's lava into streaks. Heights lead both layouts, so the instance
            // becomes height plus depth (depth 0, like the texcoord format reports) and BuildVertices maps it by position.
            if (liquidObject >= LIQUID_OBJECT_FIRST_ID && instance.m_offsetVertexData) {
                uint8_t* vertexData = data + instance.m_offsetVertexData;

                if (format == LIQUID_VERTEX_HEIGHT_TEXCOORD) {
                    memset(vertexData + 4 * vertexCount, 0, vertexCount);
                    instance.m_vertexFormat = LIQUID_VERTEX_HEIGHT_DEPTH;
                } else if (format == LIQUID_VERTEX_HEIGHT_TEXCOORD_DEPTH) {
                    memmove(vertexData + 4 * vertexCount, vertexData + 8 * vertexCount, vertexCount);
                    instance.m_vertexFormat = LIQUID_VERTEX_HEIGHT_DEPTH;
                }
            }
        }
    }
}

uint32_t AddName(std::vector<char>& names, std::vector<uint32_t>& offsets, const char* name, size_t length) {
    offsets.push_back(static_cast<uint32_t>(names.size()));
    names.insert(names.end(), name, name + length);
    names.push_back('\0');
    return static_cast<uint32_t>(offsets.size() - 1);
}

// Builds one name table from the file's own list plus any FileDataID placements, returning which defs resolved.
template <typename Def>
std::vector<bool> BuildPlacementNames(Def* defs, uint32_t defCount, uint16_t fileDataIdFlag, const uint8_t* names, uint32_t namesSize, const uint32_t* nameOffsets, uint32_t nameCount, std::vector<char>& outNames, std::vector<uint32_t>& outOffsets, uint32_t& unresolved) {
    outNames.clear();
    outOffsets.clear();

    for (uint32_t i = 0; i < nameCount; i++) {
        uint32_t offset = nameOffsets[i];
        const char* name = offset < namesSize ? reinterpret_cast<const char*>(names + offset) : "";
        size_t length = offset < namesSize ? strnlen(name, namesSize - offset) : 0;
        AddName(outNames, outOffsets, name, length);
    }

    std::unordered_map<uint32_t, uint32_t> byFileDataId;
    std::vector<bool> valid(defCount, false);

    for (uint32_t i = 0; i < defCount; i++) {
        Def& def = defs[i];
        uint32_t index = def.m_nameId;

        if (def.m_flags & fileDataIdFlag) {
            def.m_flags = static_cast<uint16_t>(def.m_flags & ~fileDataIdFlag);
            auto found = byFileDataId.find(def.m_nameId);

            if (found != byFileDataId.end()) {
                index = found->second;
            } else {
                const char* path = HoT::Models::Fdid::ResolveModel(def.m_nameId);
                index = path ? AddName(outNames, outOffsets, path, strlen(path)) : INVALID_NAME;
                byFileDataId.emplace(def.m_nameId, index);
            }
        } else if (index >= nameCount) {
            index = INVALID_NAME;
        }

        if (index != INVALID_NAME && !outNames[outOffsets[index]]) {
            index = INVALID_NAME;
        }

        if (index == INVALID_NAME) {
            unresolved++;
            def.m_nameId = 0;
            continue;
        }

        def.m_nameId = index;
        valid[i] = true;
    }

    return valid;
}

void AppendRefs(std::vector<uint32_t>& refs, const uint8_t* data, uint32_t size, const std::vector<bool>& valid, uint32_t& count) {
    const uint8_t* end = data + (size / sizeof(uint32_t)) * sizeof(uint32_t);

    for (const uint8_t* p = data; p < end; p += sizeof(uint32_t)) {
        uint32_t index = ReadU32(p);

        if (index < valid.size() && valid[index]) {
            refs.push_back(index);
            count++;
        }
    }
}

struct ChunkSpan {
    uint8_t* m_data;
    uint32_t m_size;
};

}

CMapAreaSplit* CMapAreaSplit::Open(CMapArea* area, const char* fileName) {
    char texName[PATH_SIZE];
    char objName[PATH_SIZE];

    if (!SiblingName(fileName, "_tex0.adt", texName, sizeof(texName)) || !SiblingName(fileName, "_obj0.adt", objName, sizeof(objName))) {
        return nullptr;
    }

    SFileImpl* texFile = nullptr;

    if (!SFileOpenFile(texName, &texFile) || !texFile) {
        return nullptr;
    }

    SFileImpl* objFile = nullptr;
    SFileOpenFile(objName, &objFile);

    CMapAreaSplit* split = new CMapAreaSplit();
    memset(split->m_parts, 0, sizeof(split->m_parts));
    memset(split->m_chunks, 0, sizeof(split->m_chunks));
    memset(split->m_chunkInfo, 0, sizeof(split->m_chunkInfo));

    SFileImpl* files[NUM_PARTS] = { area->m_file, texFile, objFile };

    for (uint32_t i = 0; i < NUM_PARTS; i++) {
        Part& part = split->m_parts[i];
        part.m_area = area;
        part.m_index = i;

        if (i == PART_ROOT) {
            part.m_file = area->m_file;
            part.m_asyncObject = area->m_asyncObject;
            part.m_buffer = static_cast<uint8_t*>(area->m_fileBuffer);
            part.m_size = static_cast<uint32_t>(area->m_fileSize);
        } else if (files[i]) {
            uint32_t size = SFileGetFileSize(files[i], nullptr);

            if (size < CHUNK_HEADER_SIZE) {
                SFileCloseFile(files[i]);
                continue;
            }

            part.m_file = files[i];
            part.m_size = size;
            part.m_buffer = static_cast<uint8_t*>(CMapArea::AllocAsyncLoadBuffer(static_cast<int32_t>(size)));
            part.m_asyncObject = AsyncFileReadAllocObject();
            part.m_asyncObject->m_file = part.m_file;
            part.m_asyncObject->m_buffer = part.m_buffer;
            part.m_asyncObject->m_size = part.m_size;
        }

        if (part.m_asyncObject) {
            part.m_asyncObject->m_userArg = &part;
            part.m_asyncObject->m_userPostloadCallback = reinterpret_cast<void*>(&CMapAreaSplit::AsyncCallback);
        }
    }

    return split;
}

void CMapAreaSplit::Queue() {
    for (uint32_t i = PART_TEX; i < NUM_PARTS; i++) {
        if (this->m_parts[i].m_asyncObject) {
            AsyncFileReadObject(this->m_parts[i].m_asyncObject, 0);
        }
    }
}

void CMapAreaSplit::AsyncCallback(void* param) {
    Part* part = static_cast<Part*>(param);
    CMapArea* area = part->m_area;
    CMapAreaSplit* split = area->m_split;

    AsyncFileReadDestroyObject(part->m_asyncObject);
    part->m_asyncObject = nullptr;
    part->m_file = nullptr;

    if (part->m_index == PART_ROOT) {
        area->m_file = nullptr;
    }

    // The area counts as loading until every part is in, so waiters move on to whichever read is still out.
    for (Part& other : split->m_parts) {
        if (other.m_asyncObject) {
            area->m_asyncObject = other.m_asyncObject;
            return;
        }
    }

    split->Process();
    area->m_asyncObject = nullptr;
}

void CMapAreaSplit::Cancel() {
    CMapArea* area = this->m_parts[PART_ROOT].m_area;

    for (Part& part : this->m_parts) {
        if (!part.m_asyncObject) {
            continue;
        }

        if (!AsyncFile::Cancel(part.m_asyncObject, CMapArea::FreeAsyncObject)) {
            part.m_buffer = nullptr;

            if (part.m_index == PART_ROOT) {
                area->m_fileBuffer = nullptr;
            }
        }

        part.m_asyncObject = nullptr;
        part.m_file = nullptr;
    }

    area->m_asyncObject = nullptr;
    area->m_file = nullptr;
}

void CMapAreaSplit::Release() {
    this->ReleaseHeightTextures();

    for (uint32_t i = PART_TEX; i < NUM_PARTS; i++) {
        Part& part = this->m_parts[i];

        if (part.m_buffer) {
            CMapArea::FreeAsyncLoadBuffer(part.m_buffer, static_cast<int32_t>(part.m_size));
            part.m_buffer = nullptr;
        }
    }
}

// HoT: the MHID texture opens on first use, so only maps that draw the height blend load any.
const CMapAreaSplit::HeightTexture* CMapAreaSplit::GetHeightTexture(int32_t textureId) {
    if (textureId < 0 || static_cast<uint32_t>(textureId) >= this->m_heightTextures.size()) {
        return nullptr;
    }

    HeightTexture& height = this->m_heightTextures[textureId];

    if (!height.m_loaded) {
        height.m_loaded = true;

        if (height.m_nameOffset != INVALID_NAME) {
            height.m_texture = CMap::LoadTexture(this->m_heightNames.data() + height.m_nameOffset);
        }
    }

    return &height;
}

void CMapAreaSplit::ReleaseHeightTextures() {
    for (HeightTexture& height : this->m_heightTextures) {
        if (height.m_texture) {
            HandleClose(reinterpret_cast<HOBJECT>(height.m_texture));
            height.m_texture = nullptr;
        }

        height.m_loaded = false;
    }
}

void CMapAreaSplit::Process() {
    Part& root = this->m_parts[PART_ROOT];
    Part& tex = this->m_parts[PART_TEX];
    Part& obj = this->m_parts[PART_OBJ];
    CMapArea* area = root.m_area;

    uint8_t* rootChunks[256] = {};
    uint32_t rootCount = 0;
    SMAreaHeader* header = nullptr;
    ChunkSpan mh2o = {};
    ChunkSpan mfbo = {};

    WalkChunks(root.m_buffer, root.m_size, [&](uint32_t token, uint8_t* chunk, uint32_t size) {
        switch (token) {
            case SIffChunk::TOKEN_MHDR:
                if (size >= sizeof(SMAreaHeader)) {
                    header = reinterpret_cast<SMAreaHeader*>(ChunkData(chunk));
                }

                break;

            case SIffChunk::TOKEN_MH2O:
                mh2o = { ChunkData(chunk), size };
                break;

            case SIffChunk::TOKEN_MFBO:
                mfbo = { ChunkData(chunk), size };
                break;

            case SIffChunk::TOKEN_MCNK:
                if (rootCount < 256 && size >= sizeof(SMChunk)) {
                    rootChunks[rootCount] = chunk;
                }

                rootCount++;
                break;
        }
    });

    ChunkSpan texChunks[256] = {};
    uint32_t texCount = 0;
    ChunkSpan textureNames = {};
    ChunkSpan textureIds = {};
    ChunkSpan textureFlags = {};
    ChunkSpan textureParams = {};
    ChunkSpan heightIds = {};

    if (tex.m_buffer) {
        WalkChunks(tex.m_buffer, tex.m_size, [&](uint32_t token, uint8_t* chunk, uint32_t size) {
            switch (token) {
                case SIffChunk::TOKEN_MTEX:
                    textureNames = { ChunkData(chunk), size };
                    break;

                case SIffChunk::TOKEN_MDID:
                    textureIds = { ChunkData(chunk), size };
                    break;

                case SIffChunk::TOKEN_MTXF:
                    textureFlags = { ChunkData(chunk), size };
                    break;

                case SIffChunk::TOKEN_MTXP:
                    textureParams = { ChunkData(chunk), size };
                    break;

                case SIffChunk::TOKEN_MHID:
                    heightIds = { ChunkData(chunk), size };
                    break;

                case SIffChunk::TOKEN_MCNK:
                    if (texCount < 256) {
                        texChunks[texCount++] = { ChunkData(chunk), size };
                    }

                    break;
            }
        });
    }

    ChunkSpan objChunks[256] = {};
    uint32_t objCount = 0;
    ChunkSpan modelNames = {};
    ChunkSpan modelOffsets = {};
    ChunkSpan mapObjNames = {};
    ChunkSpan mapObjOffsets = {};
    ChunkSpan doodadDefs = {};
    ChunkSpan mapObjDefs = {};

    if (obj.m_buffer) {
        WalkChunks(obj.m_buffer, obj.m_size, [&](uint32_t token, uint8_t* chunk, uint32_t size) {
            switch (token) {
                case SIffChunk::TOKEN_MMDX:
                    modelNames = { ChunkData(chunk), size };
                    break;

                case SIffChunk::TOKEN_MMID:
                    modelOffsets = { ChunkData(chunk), size };
                    break;

                case SIffChunk::TOKEN_MWMO:
                    mapObjNames = { ChunkData(chunk), size };
                    break;

                case SIffChunk::TOKEN_MWID:
                    mapObjOffsets = { ChunkData(chunk), size };
                    break;

                case SIffChunk::TOKEN_MDDF:
                    doodadDefs = { ChunkData(chunk), size };
                    break;

                case SIffChunk::TOKEN_MODF:
                    mapObjDefs = { ChunkData(chunk), size };
                    break;

                case SIffChunk::TOKEN_MCNK:
                    if (objCount < 256) {
                        objChunks[objCount++] = { ChunkData(chunk), size };
                    }

                    break;
            }
        });
    }

    if (rootCount != 256) {
        LOG_WARN << "split-adt: tile " << area->m_index.x << "," << area->m_index.y << " has " << rootCount << " root chunks, missing ones load flat";
    }

    area->m_header = header ? header : &s_emptyAreaHeader;

    if (area->m_header->m_flags & SMAreaHeader::HAS_FLYING_BBOX) {
        if (mfbo.m_size >= FLYING_BBOX_SIZE) {
            area->m_flyingBbox = reinterpret_cast<int16_t*>(mfbo.m_data);
        } else {
            area->m_header->m_flags &= ~SMAreaHeader::HAS_FLYING_BBOX;
        }
    }

    if (mh2o.m_size >= 256 * sizeof(SMLiquidChunkDesc)) {
        NormalizeLiquid(mh2o.m_data, mh2o.m_size);
        void* mem = SMemAlloc(sizeof(Liquid::CAreaData), __FILE__, __LINE__, 0);
        Liquid::CAreaData* liquid = mem ? new (mem) Liquid::CAreaData(nullptr) : nullptr;
        area->m_liquid = liquid;

        if (liquid) {
            liquid->SetData(mh2o.m_data);
        }
    }

    // MTEX wins when both are present, otherwise every MDID entry becomes a resolved path or an empty slot.
    this->m_textureNames.clear();
    uint32_t unresolvedTextures = 0;

    if (textureNames.m_size) {
        this->m_textureNames.assign(textureNames.m_data, textureNames.m_data + textureNames.m_size);

        if (this->m_textureNames.back() != '\0') {
            this->m_textureNames.push_back('\0');
        }
    } else {
        for (uint32_t i = 0; i + sizeof(uint32_t) <= textureIds.m_size; i += sizeof(uint32_t)) {
            const char* path = HoT::Models::Fdid::ResolveTexture(ReadU32(textureIds.m_data + i));

            if (!path) {
                unresolvedTextures++;
                path = "";
            }

            this->m_textureNames.insert(this->m_textureNames.end(), path, path + strlen(path) + 1);
        }
    }

    uint32_t textureCount = static_cast<uint32_t>(std::count(this->m_textureNames.begin(), this->m_textureNames.end(), '\0'));

    // HoT: like retail CMapArea::FinishLoad, MTXP flags win over MTXF, both keep the layer texture scale in bits 4-7.
    this->m_textureFlags.clear();

    if (textureCount && textureParams.m_size / TEXTURE_PARAMS_SIZE >= textureCount) {
        this->m_textureFlags.resize(textureCount);

        for (uint32_t i = 0; i < textureCount; i++) {
            this->m_textureFlags[i] = static_cast<int32_t>(ReadU32(textureParams.m_data + i * TEXTURE_PARAMS_SIZE));
        }

        area->m_textureFlags = this->m_textureFlags.data();
    } else if (textureFlags.m_size / sizeof(int32_t) >= textureCount) {
        area->m_textureFlags = reinterpret_cast<int32_t*>(textureFlags.m_data);
    }

    // HoT: like retail CMapArea::FinishLoad, a texture without MTXP gets height scale 0 and offset 1.
    this->ReleaseHeightTextures();
    this->m_heightTextures.assign(textureCount, HeightTexture { INVALID_NAME, 0, 0.0f, 1.0f, nullptr, false });
    this->m_heightNames.clear();
    bool hasParams = textureCount && textureParams.m_size / TEXTURE_PARAMS_SIZE >= textureCount;
    uint32_t heightIdCount = heightIds.m_size / sizeof(uint32_t);

    for (uint32_t i = 0; i < textureCount; i++) {
        HeightTexture& height = this->m_heightTextures[i];

        if (hasParams) {
            const uint8_t* params = textureParams.m_data + i * TEXTURE_PARAMS_SIZE;
            float scale;
            float offset;
            memcpy(&scale, params + 4, sizeof(scale));
            memcpy(&offset, params + 8, sizeof(offset));
            height.m_flags = ReadU32(params);

            if (std::isfinite(scale) && std::isfinite(offset)) {
                height.m_scale = scale;
                height.m_offset = offset;
            }
        }

        uint32_t heightId = i < heightIdCount ? ReadU32(heightIds.m_data + i * sizeof(uint32_t)) : 0;
        const char* path = heightId ? HoT::Models::Fdid::ResolveTexture(heightId) : nullptr;

        if (path && path[0]) {
            height.m_nameOffset = static_cast<uint32_t>(this->m_heightNames.size());
            this->m_heightNames.insert(this->m_heightNames.end(), path, path + strlen(path) + 1);
        }
    }

    uint32_t unresolvedModels = 0;
    uint32_t doodadCount = doodadDefs.m_size / sizeof(SMDoodadDef);
    uint32_t mapObjCount = mapObjDefs.m_size / sizeof(SMMapObjDef);

    std::vector<bool> doodadValid = BuildPlacementNames(reinterpret_cast<SMDoodadDef*>(doodadDefs.m_data), doodadCount, DOODAD_FLAG_FILE_DATA_ID, modelNames.m_data, modelNames.m_size, reinterpret_cast<const uint32_t*>(modelOffsets.m_data), modelOffsets.m_size / sizeof(uint32_t), this->m_modelNames, this->m_modelNameOffsets, unresolvedModels);
    std::vector<bool> mapObjValid = BuildPlacementNames(reinterpret_cast<SMMapObjDef*>(mapObjDefs.m_data), mapObjCount, MAPOBJ_FLAG_FILE_DATA_ID, mapObjNames.m_data, mapObjNames.m_size, reinterpret_cast<const uint32_t*>(mapObjOffsets.m_data), mapObjOffsets.m_size / sizeof(uint32_t), this->m_mapObjNames, this->m_mapObjNameOffsets, unresolvedModels);

    if (unresolvedTextures || unresolvedModels) {
        LOG_WARN << "split-adt: tile " << area->m_index.x << "," << area->m_index.y << " left " << unresolvedTextures << " textures and " << unresolvedModels << " placements unresolved";
    }

    bool bigAlpha = CMap::header.m_flags & SMMapHeader::BIG_ALPHA;
    uint32_t refStart[256];
    this->m_refs.clear();
    this->m_ownedAlpha.clear();

    for (uint32_t i = 0; i < 256; i++) {
        CMapChunkParts& parts = this->m_chunks[i];
        memset(&parts, 0, sizeof(parts));
        refStart[i] = static_cast<uint32_t>(this->m_refs.size());

        if (!rootChunks[i]) {
            parts.m_headerChunk = FlatChunkHeader();
            parts.m_heights = s_flatHeights;
            parts.m_normals = s_flatNormals;
            continue;
        }

        parts.m_headerChunk = reinterpret_cast<SIffChunk*>(rootChunks[i]);
        SMChunk* chunkHeader = reinterpret_cast<SMChunk*>(ChunkData(rootChunks[i]));
        uint32_t soundSize = 0;

        WalkChunks(ChunkData(rootChunks[i]) + sizeof(SMChunk), parts.m_headerChunk->m_size - sizeof(SMChunk), [&](uint32_t token, uint8_t* chunk, uint32_t size) {
            switch (token) {
                case SIffChunk::TOKEN_MCVT:
                    if (size >= VERTEX_COUNT * sizeof(float)) {
                        parts.m_heights = reinterpret_cast<float*>(ChunkData(chunk));
                    }

                    break;

                case SIffChunk::TOKEN_MCCV:
                    if (size >= VERTEX_COUNT * sizeof(uint32_t)) {
                        parts.m_vertexShading = reinterpret_cast<uint32_t*>(ChunkData(chunk));
                    }

                    break;

                case SIffChunk::TOKEN_MCNR:
                    if (size >= NORMAL_SIZE) {
                        parts.m_normals = reinterpret_cast<int8_t*>(ChunkData(chunk));
                    }

                    break;

                case SIffChunk::TOKEN_MCSE:
                    parts.m_soundEmitters = reinterpret_cast<CWSoundEmitter*>(ChunkData(chunk));
                    soundSize = size;
                    break;
            }
        });

        if (!parts.m_heights) {
            parts.m_heights = s_flatHeights;
        }

        if (!parts.m_normals) {
            parts.m_normals = s_flatNormals;
        }

        uint32_t layerSize = 0;
        uint32_t alphaSize = 0;
        uint32_t shadowSize = 0;

        if (i < texCount) {
            WalkChunks(texChunks[i].m_data, texChunks[i].m_size, [&](uint32_t token, uint8_t* chunk, uint32_t size) {
                switch (token) {
                    case SIffChunk::TOKEN_MCLY:
                        parts.m_layers = reinterpret_cast<SMLayer*>(ChunkData(chunk));
                        layerSize = size;
                        break;

                    case SIffChunk::TOKEN_MCAL:
                        parts.m_alpha = ChunkData(chunk);
                        alphaSize = size;
                        break;

                    case SIffChunk::TOKEN_MCSH:
                        parts.m_shadowMap = ChunkData(chunk);
                        shadowSize = size;
                        break;
                }
            });
        }

        uint32_t layerCount = textureCount ? std::min<uint32_t>(layerSize / sizeof(SMLayer), LAYER_LIMIT) : 0;
        bool rehomeAlpha = false;

        for (uint32_t layer = 0; layer < layerCount; layer++) {
            SMLayer& entry = parts.m_layers[layer];

            if (entry.m_textureId >= textureCount) {
                entry.m_textureId = 0;
            }

            if (!(entry.m_flags & SMLayer::USE_ALPHA_MAP)) {
                entry.m_flags &= ~SMLayer::ALPHA_MAP_COMPRESSED;
                continue;
            }

            uint32_t available = entry.m_offsetInMCAL < alphaSize ? alphaSize - entry.m_offsetInMCAL : 0;
            bool fits;

            if (!bigAlpha) {
                entry.m_flags &= ~SMLayer::ALPHA_MAP_COMPRESSED;
                fits = available >= ALPHA_MAP_SIZE_4BIT;
            } else if (entry.m_flags & SMLayer::ALPHA_MAP_COMPRESSED) {
                ALPHA_CHECK check = CheckCompressedAlpha(parts.m_alpha + entry.m_offsetInMCAL, available);
                fits = check != ALPHA_TRUNCATED;
                rehomeAlpha |= check == ALPHA_SPANS_ROWS;
            } else {
                fits = available >= ALPHA_MAP_SIZE;
            }

            if (!fits) {
                entry.m_flags &= ~(SMLayer::USE_ALPHA_MAP | SMLayer::ALPHA_MAP_COMPRESSED);
            }
        }

        // Decompressing into a chunk-owned block keeps the row decoder on data it can actually read.
        if (rehomeAlpha) {
            std::vector<uint8_t> owned;

            for (uint32_t layer = 0; layer < layerCount; layer++) {
                SMLayer& entry = parts.m_layers[layer];

                if (!(entry.m_flags & SMLayer::USE_ALPHA_MAP)) {
                    continue;
                }

                uint32_t offset = static_cast<uint32_t>(owned.size());
                owned.resize(offset + ALPHA_MAP_SIZE);

                if (entry.m_flags & SMLayer::ALPHA_MAP_COMPRESSED) {
                    DecodeCompressedAlpha(parts.m_alpha + entry.m_offsetInMCAL, alphaSize - entry.m_offsetInMCAL, owned.data() + offset);
                    entry.m_flags &= ~SMLayer::ALPHA_MAP_COMPRESSED;
                } else {
                    memcpy(owned.data() + offset, parts.m_alpha + entry.m_offsetInMCAL, ALPHA_MAP_SIZE);
                }

                entry.m_offsetInMCAL = offset;
            }

            alphaSize = static_cast<uint32_t>(owned.size());
            this->m_ownedAlpha.push_back(std::move(owned));
            parts.m_alpha = this->m_ownedAlpha.back().data();
        }

        if (chunkHeader->m_flags & SMChunk::HIGH_RES_HOLES) {
            uint64_t holes;
            memcpy(&holes, &chunkHeader->m_ofsHeight, sizeof(holes));
            chunkHeader->m_holes = CollapseHoles(holes);
            chunkHeader->m_ofsHeight = 0;
            chunkHeader->m_ofsNormal = 0;
            chunkHeader->m_flags &= ~SMChunk::HIGH_RES_HOLES;
        }

        if (parts.m_shadowMap && shadowSize >= SHADOW_MAP_SIZE) {
            chunkHeader->m_flags |= SMChunk::HAS_SHADOW_MAP;
        } else {
            parts.m_shadowMap = nullptr;
            chunkHeader->m_flags &= ~SMChunk::HAS_SHADOW_MAP;
        }

        chunkHeader->m_flags &= ~LIQUID_FLAGS;
        chunkHeader->m_nLayers = layerCount;
        chunkHeader->m_sizeAlpha = alphaSize + CHUNK_HEADER_SIZE;
        chunkHeader->m_sizeShadow = parts.m_shadowMap ? SHADOW_MAP_SIZE : 0;
        chunkHeader->m_sizeLiquid = 0;
        chunkHeader->m_nSndEmitters = soundSize / sizeof(CWSoundEmitter);

        if (!chunkHeader->m_nSndEmitters) {
            parts.m_soundEmitters = nullptr;
        }

        uint32_t doodadRefs = 0;
        uint32_t mapObjRefs = 0;

        if (i < objCount) {
            ChunkSpan mcrd = {};
            ChunkSpan mcrw = {};

            WalkChunks(objChunks[i].m_data, objChunks[i].m_size, [&](uint32_t token, uint8_t* chunk, uint32_t size) {
                if (token == SIffChunk::TOKEN_MCRD) {
                    mcrd = { ChunkData(chunk), size };
                } else if (token == SIffChunk::TOKEN_MCRW) {
                    mcrw = { ChunkData(chunk), size };
                }
            });

            AppendRefs(this->m_refs, mcrd.m_data, mcrd.m_size, doodadValid, doodadRefs);
            AppendRefs(this->m_refs, mcrw.m_data, mcrw.m_size, mapObjValid, mapObjRefs);
        }

        chunkHeader->m_nDoodadRefs = doodadRefs;
        chunkHeader->m_nMapObjRefs = mapObjRefs;
    }

    for (uint32_t i = 0; i < 256; i++) {
        this->m_chunks[i].m_refs = this->m_refs.data() + refStart[i];
    }

    area->m_chunkInfo = this->m_chunkInfo;
    area->m_doodadDef = reinterpret_cast<SMDoodadDef*>(doodadDefs.m_data);
    area->m_doodadDefCount = static_cast<int32_t>(doodadCount);
    area->m_mapObjDef = reinterpret_cast<SMMapObjDef*>(mapObjDefs.m_data);
    area->m_mapObjDefCount = static_cast<int32_t>(mapObjCount);
    area->m_m2FileNames = this->m_modelNames.data();
    area->m_modelFilenamesOffsets = this->m_modelNameOffsets.data();
    area->m_wmoFileNames = this->m_mapObjNames.data();
    area->m_wmoFilenamesOffsets = this->m_mapObjNameOffsets.data();
    area->LoadTextures(this->m_textureNames.data(), static_cast<uint32_t>(this->m_textureNames.size()));
}
