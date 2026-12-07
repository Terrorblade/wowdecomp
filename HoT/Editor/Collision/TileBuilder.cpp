#include "HoT/Editor/Collision/TileBuilder.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <memory>
#include <thread>
#include <unordered_map>
#include <vector>
#include "DetourAlloc.h"
#include "DetourNavMesh.h"
#include "DetourNavMeshBuilder.h"
#include "Engine/Source/Os/OsFile.h"
#include "HoT/Editor/Collision/CollisionFiles.h"
#include "HoT/Editor/Collision/NavMeshStore.h"
#include "HoT/Editor/Collision/VMapStore.h"
#include "Recast.h"
#include "WoW/Source/DB/DBClient/DBClient.h"

namespace HoT::Editor::Collision::TileBuilder {

static const float kGridSize = 533.3333f;
static const int32_t kV9Size = 129;
static const int32_t kV9SizeSq = kV9Size * kV9Size;
static const int32_t kV8Size = 128;
static const int32_t kV8SizeSq = kV8Size * kV8Size;
static const float kGridPartSize = kGridSize / kV8Size;
static const float kInvalidLiquidHeight = -500.0f;
static const float kInvalidLiquidHeightMax = 5000.0f;
static const float kMaxWadeDepth = 1.8f;
static const float kWalkableAngleSteep = 70.0f;
static const float kWalkableAngle = 50.0f;
static const uint32_t kMapVersionMagic = 0x392E3176;

static const uint32_t MAP_HEIGHT_NO_HEIGHT = 0x0001;
static const uint32_t MAP_HEIGHT_AS_INT16 = 0x0002;
static const uint32_t MAP_HEIGHT_AS_INT8 = 0x0004;
static const uint8_t MAP_LIQUID_NO_TYPE = 0x01;
static const uint8_t MAP_LIQUID_NO_HEIGHT = 0x02;
static const uint8_t MAP_LIQUID_TYPE_WATER = 0x01;
static const uint8_t MAP_LIQUID_TYPE_OCEAN = 0x02;
static const uint8_t MAP_LIQUID_TYPE_MAGMA = 0x04;
static const uint8_t MAP_LIQUID_TYPE_SLIME = 0x08;
static const uint8_t MAP_LIQUID_TYPE_DARK_WATER = 0x10;

static const uint8_t NAV_AREA_ALL_MASK = 0x3F;
static const uint8_t NAV_AREA_MAX_VALUE = NavMesh::NAV_AREA_GROUND;
static const uint8_t NAV_AREA_MIN_VALUE = NavMesh::NAV_AREA_SHALLOW_LIQUID;

enum Spot {
    SPOT_TOP = 1,
    SPOT_RIGHT = 2,
    SPOT_LEFT = 3,
    SPOT_BOTTOM = 4,
    SPOT_ENTIRE = 5,
};

#pragma pack(push, 1)
struct MapFileHeader {
    uint32_t m_mapMagic;
    uint32_t m_versionMagic;
    uint32_t m_buildMagic;
    uint32_t m_areaMapOffset;
    uint32_t m_areaMapSize;
    uint32_t m_heightMapOffset;
    uint32_t m_heightMapSize;
    uint32_t m_liquidMapOffset;
    uint32_t m_liquidMapSize;
    uint32_t m_holesOffset;
    uint32_t m_holesSize;
};

struct MapHeightHeader {
    uint32_t m_fourcc;
    uint32_t m_flags;
    float m_gridHeight;
    float m_gridMaxHeight;
};

struct MapLiquidHeader {
    uint32_t m_fourcc;
    uint8_t m_flags;
    uint8_t m_liquidFlags;
    uint16_t m_liquidType;
    uint8_t m_offsetX;
    uint8_t m_offsetY;
    uint8_t m_width;
    uint8_t m_height;
    float m_liquidLevel;
};

struct MmapTileHeader {
    uint32_t m_magic;
    uint32_t m_dtVersion;
    uint32_t m_mmapVersion;
    uint32_t m_size;
    char m_usesLiquids;
    char m_padding[3];
};
#pragma pack(pop)

static_assert(sizeof(MapFileHeader) == 44, "map file header is 44 bytes");
static_assert(sizeof(MapHeightHeader) == 16, "map height header is 16 bytes");
static_assert(sizeof(MapLiquidHeader) == 16, "map liquid header is 16 bytes");
static_assert(sizeof(MmapTileHeader) == 20, "mmtile header is 20 bytes");

struct MeshData {
    std::vector<float> m_solidVerts;
    std::vector<int32_t> m_solidTris;
    std::vector<float> m_liquidVerts;
    std::vector<int32_t> m_liquidTris;
    std::vector<uint8_t> m_liquidType;
    std::vector<float> m_wadeVerts;
    std::vector<int32_t> m_wadeTris;
    std::vector<float> m_offMeshConnections;
    std::vector<float> m_offMeshRads;
    std::vector<uint8_t> m_offMeshDirs;
    std::vector<uint8_t> m_offMeshAreas;
    std::vector<uint16_t> m_offMeshFlags;
};

struct Job {
    uint32_t m_mapId = 0;
    int32_t m_gx = 0;
    int32_t m_gy = 0;
    std::string m_root;
    std::unordered_map<uint32_t, uint8_t> m_liquidAreas;
    std::atomic<bool> m_done { false };
    Result m_result;
};

struct Request {
    uint32_t m_mapId;
    int32_t m_gx;
    int32_t m_gy;
};

struct SubTile {
    rcCompactHeightfield* m_chf = nullptr;
    rcHeightfield* m_solid = nullptr;
    rcContourSet* m_cset = nullptr;
    rcPolyMesh* m_pmesh = nullptr;
    rcPolyMeshDetail* m_dmesh = nullptr;

    ~SubTile() {
        rcFreeCompactHeightfield(this->m_chf);
        rcFreeContourSet(this->m_cset);
        rcFreeHeightField(this->m_solid);
        rcFreePolyMesh(this->m_pmesh);
        rcFreePolyMeshDetail(this->m_dmesh);
    }
};

static std::deque<Request> s_queue;
static std::shared_ptr<Job> s_job;
static uint32_t s_nextId = 1;
static Result s_last;

static void GetLoopVars(Spot portion, int32_t& loopStart, int32_t& loopEnd, int32_t& loopInc) {
    switch (portion) {
        case SPOT_ENTIRE:
            loopStart = 0;
            loopEnd = kV8SizeSq;
            loopInc = 1;
            break;
        case SPOT_TOP:
            loopStart = 0;
            loopEnd = kV8Size;
            loopInc = 1;
            break;
        case SPOT_LEFT:
            loopStart = 0;
            loopEnd = kV8SizeSq - kV8Size + 1;
            loopInc = kV8Size;
            break;
        case SPOT_RIGHT:
            loopStart = kV8Size - 1;
            loopEnd = kV8SizeSq;
            loopInc = kV8Size;
            break;
        case SPOT_BOTTOM:
            loopStart = kV8SizeSq - kV8Size;
            loopEnd = kV8SizeSq;
            loopInc = 1;
            break;
    }
}

static void GetHeightCoord(int32_t index, bool v9, float xOffset, float yOffset, float* coord, const float* v) {
    if (v9) {
        coord[0] = (xOffset + index % kV9Size * kGridPartSize) * -1.0f;
        coord[1] = (yOffset + (index / kV9Size) * kGridPartSize) * -1.0f;
    } else {
        coord[0] = (xOffset + index % kV8Size * kGridPartSize + kGridPartSize / 2.0f) * -1.0f;
        coord[1] = (yOffset + (index / kV8Size) * kGridPartSize + kGridPartSize / 2.0f) * -1.0f;
    }

    coord[2] = v[index];
}

static void GetHeightTriangle(int32_t square, Spot triangle, int32_t* indices, bool liquid) {
    int32_t rowOffset = square / kV8Size;

    if (!liquid) {
        switch (triangle) {
            case SPOT_TOP:
                indices[0] = square + rowOffset;
                indices[1] = square + 1 + rowOffset;
                indices[2] = kV9SizeSq + square;
                break;
            case SPOT_LEFT:
                indices[0] = square + rowOffset;
                indices[1] = kV9SizeSq + square;
                indices[2] = square + kV9Size + rowOffset;
                break;
            case SPOT_RIGHT:
                indices[0] = square + 1 + rowOffset;
                indices[1] = square + kV9Size + 1 + rowOffset;
                indices[2] = kV9SizeSq + square;
                break;
            case SPOT_BOTTOM:
                indices[0] = kV9SizeSq + square;
                indices[1] = square + kV9Size + 1 + rowOffset;
                indices[2] = square + kV9Size + rowOffset;
                break;
            default:
                break;
        }

        return;
    }

    switch (triangle) {
        case SPOT_TOP:
            indices[0] = square + rowOffset;
            indices[1] = square + 1 + rowOffset;
            indices[2] = square + kV9Size + 1 + rowOffset;
            break;
        case SPOT_BOTTOM:
            indices[0] = square + rowOffset;
            indices[1] = square + kV9Size + 1 + rowOffset;
            indices[2] = square + kV9Size + rowOffset;
            break;
        default:
            break;
    }
}

static bool IsHole(int32_t square, const uint16_t holes[16][16]) {
    static const uint16_t holetabH[4] = { 0x1111, 0x2222, 0x4444, 0x8888 };
    static const uint16_t holetabV[4] = { 0x000F, 0x00F0, 0x0F00, 0xF000 };
    int32_t row = square / 128;
    int32_t col = square % 128;
    int32_t cellRow = row / 8;
    int32_t cellCol = col / 8;
    int32_t holeRow = row % 8 / 2;
    int32_t holeCol = (square - (row * 128 + cellCol * 8)) / 2;
    uint16_t hole = holes[cellRow][cellCol];
    return (hole & holetabH[holeCol] & holetabV[holeRow]) != 0;
}

static uint8_t GetLiquidType(int32_t square, const uint8_t liquidType[16][16]) {
    int32_t row = square / 128;
    int32_t col = square % 128;
    return liquidType[row / 8][col / 8];
}

static bool IsWadeableFloor(const float* verts, const int32_t* tris, int32_t triCount) {
    static const float minNormalY = cosf(kWalkableAngle / 180.0f * 3.14159265f);

    for (int32_t t = 0; t < triCount; t++) {
        const float* a = &verts[tris[t * 3] * 3];
        const float* b = &verts[tris[t * 3 + 1] * 3];
        const float* c = &verts[tris[t * 3 + 2] * 3];
        float e1[3] = { b[0] - a[0], b[1] - a[1], b[2] - a[2] };
        float e2[3] = { c[0] - a[0], c[1] - a[1], c[2] - a[2] };
        float n[3] = { e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0] };
        float length = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);

        if (length <= 0.0f || fabsf(n[1]) / length <= minNormalY) {
            return false;
        }
    }

    return true;
}

template <typename T>
static bool ReadArray(const std::vector<uint8_t>& file, size_t offset, T* out, size_t count) {
    if (offset > file.size() || count * sizeof(T) > file.size() - offset) {
        return false;
    }

    memcpy(out, file.data() + offset, count * sizeof(T));
    return true;
}

static bool LoadMapPortion(const Job& job, int32_t tileX, int32_t tileY, MeshData& meshData, Spot portion) {
    std::vector<uint8_t> file;

    if (tileX < 0 || tileY < 0 || tileX > 63 || tileY > 63 || !Files::Read(Files::MapFile(job.m_root, job.m_mapId, tileY, tileX), file)) {
        return false;
    }

    MapFileHeader fheader;

    if (!ReadArray(file, 0, &fheader, 1) || fheader.m_versionMagic != kMapVersionMagic) {
        return false;
    }

    MapHeightHeader hheader;
    bool haveTerrain = ReadArray(file, fheader.m_heightMapOffset, &hheader, 1);
    bool haveLiquid = haveTerrain && fheader.m_liquidMapOffset != 0;

    if (!haveTerrain && !haveLiquid) {
        return false;
    }

    uint16_t holes[16][16] = {};
    uint8_t liquidFlags[16][16] = {};
    std::vector<int32_t> ltriangles;
    std::vector<int32_t> ttriangles;
    int32_t terrainVertBase = 0;
    int32_t wadeVertBase = 0;

    if (haveTerrain) {
        std::vector<float> v9(kV9SizeSq);
        std::vector<float> v8(kV8SizeSq);
        size_t offset = fheader.m_heightMapOffset + sizeof(hheader);

        if (hheader.m_flags & MAP_HEIGHT_NO_HEIGHT) {
            std::fill(v9.begin(), v9.end(), hheader.m_gridHeight);
            std::fill(v8.begin(), v8.end(), hheader.m_gridHeight);
        } else if (hheader.m_flags & MAP_HEIGHT_AS_INT8) {
            std::vector<uint8_t> raw9(kV9SizeSq);
            std::vector<uint8_t> raw8(kV8SizeSq);

            if (!ReadArray(file, offset, raw9.data(), raw9.size()) || !ReadArray(file, offset + raw9.size(), raw8.data(), raw8.size())) {
                return false;
            }

            float multiplier = (hheader.m_gridMaxHeight - hheader.m_gridHeight) / 255;

            for (int32_t i = 0; i < kV9SizeSq; i++) {
                v9[i] = static_cast<float>(raw9[i]) * multiplier + hheader.m_gridHeight;
            }

            for (int32_t i = 0; i < kV8SizeSq; i++) {
                v8[i] = static_cast<float>(raw8[i]) * multiplier + hheader.m_gridHeight;
            }
        } else if (hheader.m_flags & MAP_HEIGHT_AS_INT16) {
            std::vector<uint16_t> raw9(kV9SizeSq);
            std::vector<uint16_t> raw8(kV8SizeSq);

            if (!ReadArray(file, offset, raw9.data(), raw9.size()) || !ReadArray(file, offset + raw9.size() * 2, raw8.data(), raw8.size())) {
                return false;
            }

            float multiplier = (hheader.m_gridMaxHeight - hheader.m_gridHeight) / 65535;

            for (int32_t i = 0; i < kV9SizeSq; i++) {
                v9[i] = static_cast<float>(raw9[i]) * multiplier + hheader.m_gridHeight;
            }

            for (int32_t i = 0; i < kV8SizeSq; i++) {
                v8[i] = static_cast<float>(raw8[i]) * multiplier + hheader.m_gridHeight;
            }
        } else if (!ReadArray(file, offset, v9.data(), v9.size()) || !ReadArray(file, offset + v9.size() * 4, v8.data(), v8.size())) {
            return false;
        }

        if (fheader.m_holesSize != 0) {
            ReadArray(file, fheader.m_holesOffset, &holes[0][0], std::min<size_t>(fheader.m_holesSize / 2, 256));
        }

        int32_t count = static_cast<int32_t>(meshData.m_solidVerts.size() / 3);
        terrainVertBase = count;
        float xoffset = (static_cast<float>(tileX) - 32) * kGridSize;
        float yoffset = (static_cast<float>(tileY) - 32) * kGridSize;
        float coord[3];

        for (int32_t i = 0; i < kV9SizeSq; i++) {
            GetHeightCoord(i, true, xoffset, yoffset, coord, v9.data());
            meshData.m_solidVerts.insert(meshData.m_solidVerts.end(), { coord[0], coord[2], coord[1] });
        }

        for (int32_t i = 0; i < kV8SizeSq; i++) {
            GetHeightCoord(i, false, xoffset, yoffset, coord, v8.data());
            meshData.m_solidVerts.insert(meshData.m_solidVerts.end(), { coord[0], coord[2], coord[1] });
        }

        if (haveLiquid) {
            wadeVertBase = static_cast<int32_t>(meshData.m_wadeVerts.size() / 3);
            meshData.m_wadeVerts.insert(meshData.m_wadeVerts.end(), meshData.m_solidVerts.begin() + count * 3, meshData.m_solidVerts.end());
        }

        int32_t indices[3] = {};
        int32_t loopStart = 0, loopEnd = 0, loopInc = 0;
        GetLoopVars(portion, loopStart, loopEnd, loopInc);

        for (int32_t i = loopStart; i < loopEnd; i += loopInc) {
            for (int32_t j = SPOT_TOP; j <= SPOT_BOTTOM; j++) {
                GetHeightTriangle(i, static_cast<Spot>(j), indices, false);
                ttriangles.insert(ttriangles.end(), { indices[2] + count, indices[1] + count, indices[0] + count });
            }
        }
    }

    MapLiquidHeader lheader;

    if (haveLiquid && !ReadArray(file, fheader.m_liquidMapOffset, &lheader, 1)) {
        haveLiquid = false;
    }

    if (haveLiquid) {
        size_t offset = fheader.m_liquidMapOffset + sizeof(lheader);

        if (!(lheader.m_flags & MAP_LIQUID_NO_TYPE)) {
            ReadArray(file, offset + 512, &liquidFlags[0][0], 256);
            offset += 512 + 256;
        } else {
            memset(liquidFlags, lheader.m_liquidFlags, sizeof(liquidFlags));
        }

        std::vector<float> liquidMap;

        if (!(lheader.m_flags & MAP_LIQUID_NO_HEIGHT)) {
            liquidMap.resize(static_cast<size_t>(lheader.m_width) * lheader.m_height);

            if (!ReadArray(file, offset, liquidMap.data(), liquidMap.size())) {
                std::fill(liquidMap.begin(), liquidMap.end(), kInvalidLiquidHeight);
            }
        }

        int32_t count = static_cast<int32_t>(meshData.m_liquidVerts.size() / 3);
        float xoffset = (static_cast<float>(tileX) - 32) * kGridSize;
        float yoffset = (static_cast<float>(tileY) - 32) * kGridSize;

        if (!(lheader.m_flags & MAP_LIQUID_NO_HEIGHT)) {
            int32_t j = 0;

            for (int32_t i = 0; i < kV9SizeSq; i++) {
                int32_t row = i / kV9Size;
                int32_t col = i % kV9Size;
                float x = (xoffset + col * kGridPartSize) * -1.0f;
                float y = (yoffset + row * kGridPartSize) * -1.0f;

                if (row < lheader.m_offsetY || row >= lheader.m_offsetY + lheader.m_height || col < lheader.m_offsetX
                    || col >= lheader.m_offsetX + lheader.m_width) {
                    meshData.m_liquidVerts.insert(meshData.m_liquidVerts.end(), { x, kInvalidLiquidHeight, y });
                    continue;
                }

                meshData.m_liquidVerts.insert(meshData.m_liquidVerts.end(), { x, liquidMap[j], y });
                j++;
            }
        } else {
            for (int32_t i = 0; i < kV9SizeSq; i++) {
                int32_t row = i / kV9Size;
                int32_t col = i % kV9Size;
                meshData.m_liquidVerts.insert(meshData.m_liquidVerts.end(),
                    { (xoffset + col * kGridPartSize) * -1.0f, lheader.m_liquidLevel, (yoffset + row * kGridPartSize) * -1.0f });
            }
        }

        int32_t indices[3] = {};
        int32_t loopStart = 0, loopEnd = 0, loopInc = 0;
        GetLoopVars(portion, loopStart, loopEnd, loopInc);

        for (int32_t i = loopStart; i < loopEnd; i += loopInc) {
            for (int32_t j = SPOT_TOP; j <= SPOT_BOTTOM; j += SPOT_BOTTOM - SPOT_TOP) {
                GetHeightTriangle(i, static_cast<Spot>(j), indices, true);
                ltriangles.insert(ltriangles.end(), { indices[2] + count, indices[1] + count, indices[0] + count });
            }
        }
    }

    if (ltriangles.empty() && ttriangles.empty()) {
        return false;
    }

    std::vector<float> lvertsCopy = meshData.m_liquidVerts;
    float* lverts = meshData.m_liquidVerts.data();
    const float* tverts = meshData.m_solidVerts.data();
    size_t lIndex = 0;
    size_t tIndex = 0;
    int32_t loopStart = 0, loopEnd = 0, loopInc = 0;
    GetLoopVars(portion, loopStart, loopEnd, loopInc);

    for (int32_t i = loopStart; i < loopEnd; i += loopInc) {
        for (int32_t j = 0; j < 2; j++, lIndex += 3, tIndex += 6) {
            bool useTerrain = true;
            bool useLiquid = true;
            bool darkWater = false;
            uint8_t liquidType = 0;

            if (meshData.m_liquidVerts.empty() || ltriangles.empty()) {
                useLiquid = false;
            } else {
                liquidType = GetLiquidType(i, liquidFlags);
                darkWater = (liquidType & MAP_LIQUID_TYPE_DARK_WATER) != 0;

                if (darkWater || (liquidType & (MAP_LIQUID_TYPE_WATER | MAP_LIQUID_TYPE_OCEAN)) != 0) {
                    liquidType = NavMesh::NAV_AREA_WATER;
                } else if ((liquidType & (MAP_LIQUID_TYPE_MAGMA | MAP_LIQUID_TYPE_SLIME)) != 0) {
                    liquidType = NavMesh::NAV_AREA_MAGMA_SLIME;
                } else {
                    useLiquid = false;
                }
            }

            if (ttriangles.empty()) {
                useTerrain = false;
            }

            const int32_t* ltris = useLiquid ? &ltriangles[lIndex] : nullptr;
            const int32_t* ttris = useTerrain ? &ttriangles[tIndex] : nullptr;

            if (useLiquid) {
                float quadHeight = 0.0f;
                uint32_t validCount = 0;

                for (uint32_t idx = 0; idx < 3; idx++) {
                    float h = lvertsCopy[ltris[idx] * 3 + 1];

                    if (h != kInvalidLiquidHeight && h < kInvalidLiquidHeightMax) {
                        quadHeight += h;
                        validCount++;
                    }
                }

                if (validCount > 0 && validCount < 3) {
                    quadHeight /= validCount;

                    for (uint32_t idx = 0; idx < 3; idx++) {
                        float& h = lverts[ltris[idx] * 3 + 1];

                        if (h == kInvalidLiquidHeight || h > kInvalidLiquidHeightMax) {
                            h = quadHeight;
                        }
                    }
                }

                if (validCount == 0) {
                    useLiquid = false;
                }
            }

            if (useTerrain && fheader.m_holesSize != 0) {
                useTerrain = !IsHole(i, holes);
            }

            bool useWade = false;

            if (useTerrain && useLiquid) {
                float minLLevel = kInvalidLiquidHeightMax;
                float maxLLevel = kInvalidLiquidHeight;

                for (uint32_t x = 0; x < 3; x++) {
                    float h = lverts[ltris[x] * 3 + 1];
                    minLLevel = std::min(minLLevel, h);
                    maxLLevel = std::max(maxLLevel, h);
                }

                float maxTLevel = kInvalidLiquidHeight;
                float minTLevel = kInvalidLiquidHeightMax;

                for (uint32_t x = 0; x < 6; x++) {
                    float h = tverts[ttris[x] * 3 + 1];
                    maxTLevel = std::max(maxTLevel, h);
                    minTLevel = std::min(minTLevel, h);
                }

                if (minLLevel > maxTLevel) {
                    useTerrain = false;
                }

                if (minTLevel > maxLLevel) {
                    useLiquid = false;
                }

                if (!useTerrain && maxLLevel - minTLevel <= kMaxWadeDepth && IsWadeableFloor(tverts, ttris, 2)) {
                    useLiquid = false;
                    useWade = true;
                }
            }

            if (darkWater) {
                useLiquid = false;
            }

            if (useLiquid) {
                meshData.m_liquidType.push_back(liquidType);
                meshData.m_liquidTris.insert(meshData.m_liquidTris.end(), ltris, ltris + 3);
            }

            if (useTerrain) {
                meshData.m_solidTris.insert(meshData.m_solidTris.end(), ttris, ttris + 6);
            }

            if (useWade) {
                for (int32_t k = 0; k < 6; k++) {
                    meshData.m_wadeTris.push_back(ttris[k] - terrainVertBase + wadeVertBase);
                }
            }
        }
    }

    return !meshData.m_solidTris.empty() || !meshData.m_liquidTris.empty() || !meshData.m_wadeTris.empty();
}

static void CleanVertices(std::vector<float>& verts, std::vector<int32_t>& tris) {
    std::unordered_map<int32_t, int32_t> remap;
    remap.reserve(tris.size());
    std::vector<float> clean;
    clean.reserve(tris.size() * 3);
    int32_t count = 0;

    for (int32_t index : tris) {
        if (!remap.try_emplace(index, count).second) {
            continue;
        }

        clean.insert(clean.end(), { verts[index * 3], verts[index * 3 + 1], verts[index * 3 + 2] });
        count++;
    }

    verts.swap(clean);

    for (int32_t& index : tris) {
        index = remap[index];
    }
}

static void LoadOffMeshConnections(const Job& job, int32_t tileX, int32_t tileY, MeshData& meshData) {
    std::vector<uint8_t> file;

    if (!Files::Read(job.m_root + "offmesh.txt", file)) {
        return;
    }

    std::string text(file.begin(), file.end());
    size_t start = 0;

    while (start < text.size()) {
        size_t end = text.find('\n', start);
        std::string line = text.substr(start, end == std::string::npos ? std::string::npos : end - start);
        start = end == std::string::npos ? text.size() : end + 1;

        float p0[3], p1[3], size;
        uint32_t mapId, tx, ty;

        if (sscanf(line.c_str(), "%u %u,%u (%f %f %f) (%f %f %f) %f", &mapId, &tx, &ty, &p0[0], &p0[1], &p0[2], &p1[0], &p1[1], &p1[2], &size) != 10) {
            continue;
        }

        if (mapId != job.m_mapId || static_cast<int32_t>(tx) != tileX || static_cast<int32_t>(ty) != tileY) {
            continue;
        }

        meshData.m_offMeshConnections.insert(meshData.m_offMeshConnections.end(), { p0[1], p0[2], p0[0], p1[1], p1[2], p1[0] });
        meshData.m_offMeshDirs.push_back(1);
        meshData.m_offMeshRads.push_back(size);
        meshData.m_offMeshAreas.push_back(0xFF);
        meshData.m_offMeshFlags.push_back(0xFF);
    }
}

static bool UsesBigBaseUnit(const std::string& tilePath) {
    std::vector<uint8_t> file;
    dtMeshHeader header;

    if (!Files::Read(tilePath, file) || !ReadArray(file, sizeof(MmapTileHeader), &header, 1) || header.magic != DT_NAVMESH_MAGIC) {
        return false;
    }

    return header.bvQuantFactor > 0.0f && header.bvQuantFactor < 2.8f;
}

static std::string FileName(const std::string& path) {
    size_t slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

static bool BuildMoveMapTile(const Job& job, int32_t tileX, int32_t tileY, MeshData& meshData, float bmin[3], float bmax[3],
    const dtNavMeshParams& navParams, bool bigBaseUnit, Result& result) {
    rcContext context(false);
    float baseUnitDim = bigBaseUnit ? 0.5333333f : 0.2666666f;
    int32_t vertexPerMap = static_cast<int32_t>(kGridSize / baseUnitDim + 0.5f);
    int32_t vertexPerTile = bigBaseUnit ? 40 : 80;
    int32_t tilesPerMap = vertexPerMap / vertexPerTile;

    rcConfig config;
    memset(&config, 0, sizeof(config));
    rcVcopy(config.bmin, bmin);
    rcVcopy(config.bmax, bmax);
    config.maxVertsPerPoly = DT_VERTS_PER_POLYGON;
    config.cs = baseUnitDim;
    config.ch = baseUnitDim;
    config.walkableSlopeAngle = kWalkableAngleSteep;
    config.walkableSlopeAngleNotSteep = kWalkableAngle;
    config.tileSize = vertexPerTile;
    config.walkableRadius = 1;
    config.borderSize = config.walkableRadius + 3;
    config.maxEdgeLen = vertexPerTile + 1;
    config.walkableHeight = bigBaseUnit ? 3 : 6;
    config.walkableClimb = bigBaseUnit ? 4 : 8;
    config.minRegionArea = rcSqr(60);
    config.mergeRegionArea = rcSqr(50);
    config.maxSimplificationError = 1.8f;
    config.detailSampleDist = config.cs * 16;
    config.detailSampleMaxError = config.ch * 1;

    if (job.m_mapId == 562) {
        config.walkableRadius = 0;
    } else if (job.m_mapId == 48) {
        config.ch *= 2;
    }

    rcCalcGridSize(config.bmin, config.bmax, config.cs, &config.width, &config.height);

    const float* tVerts = meshData.m_solidVerts.data();
    int32_t tVertCount = static_cast<int32_t>(meshData.m_solidVerts.size() / 3);
    const int32_t* tTris = meshData.m_solidTris.data();
    int32_t tTriCount = static_cast<int32_t>(meshData.m_solidTris.size() / 3);
    const float* lVerts = meshData.m_liquidVerts.data();
    int32_t lVertCount = static_cast<int32_t>(meshData.m_liquidVerts.size() / 3);
    const int32_t* lTris = meshData.m_liquidTris.data();
    int32_t lTriCount = static_cast<int32_t>(meshData.m_liquidTris.size() / 3);
    const uint8_t* lTriFlags = meshData.m_liquidType.data();
    const float* wVerts = meshData.m_wadeVerts.data();
    int32_t wVertCount = static_cast<int32_t>(meshData.m_wadeVerts.size() / 3);
    const int32_t* wTris = meshData.m_wadeTris.data();
    int32_t wTriCount = static_cast<int32_t>(meshData.m_wadeTris.size() / 3);

    std::unique_ptr<SubTile[]> tiles(new SubTile[tilesPerMap * tilesPerMap]);
    std::vector<rcPolyMesh*> pmmerge;
    std::vector<rcPolyMeshDetail*> dmmerge;
    rcConfig tileCfg = config;
    tileCfg.width = config.tileSize + config.borderSize * 2;
    tileCfg.height = config.tileSize + config.borderSize * 2;
    std::vector<uint8_t> triFlags(tTriCount);
    std::vector<uint8_t> wTriFlags(wTriCount);
    uint32_t failed = 0;

    for (int32_t y = 0; y < tilesPerMap; y++) {
        for (int32_t x = 0; x < tilesPerMap; x++) {
            SubTile& tile = tiles[x + y * tilesPerMap];
            tileCfg.bmin[0] = config.bmin[0] + x * static_cast<float>(config.tileSize * config.cs);
            tileCfg.bmin[2] = config.bmin[2] + y * static_cast<float>(config.tileSize * config.cs);
            tileCfg.bmax[0] = config.bmin[0] + (x + 1) * static_cast<float>(config.tileSize * config.cs);
            tileCfg.bmax[2] = config.bmin[2] + (y + 1) * static_cast<float>(config.tileSize * config.cs);
            tileCfg.bmin[0] -= tileCfg.borderSize * tileCfg.cs;
            tileCfg.bmin[2] -= tileCfg.borderSize * tileCfg.cs;
            tileCfg.bmax[0] += tileCfg.borderSize * tileCfg.cs;
            tileCfg.bmax[2] += tileCfg.borderSize * tileCfg.cs;

            tile.m_solid = rcAllocHeightfield();

            if (!tile.m_solid
                || !rcCreateHeightfield(&context, *tile.m_solid, tileCfg.width, tileCfg.height, tileCfg.bmin, tileCfg.bmax, tileCfg.cs, tileCfg.ch)) {
                failed++;
                continue;
            }

            std::fill(triFlags.begin(), triFlags.end(), static_cast<uint8_t>(NavMesh::NAV_AREA_GROUND_STEEP));
            rcClearUnwalkableTriangles(&context, tileCfg.walkableSlopeAngle, tVerts, tVertCount, tTris, tTriCount, triFlags.data());
            rcMarkWalkableTriangles(&context, tileCfg.walkableSlopeAngleNotSteep, tVerts, tVertCount, tTris, tTriCount, triFlags.data(),
                NavMesh::NAV_AREA_GROUND);
            rcRasterizeTriangles(&context, tVerts, tVertCount, tTris, triFlags.data(), tTriCount, *tile.m_solid, config.walkableClimb);

            if (wTriCount) {
                std::fill(wTriFlags.begin(), wTriFlags.end(), static_cast<uint8_t>(NavMesh::NAV_AREA_SHALLOW_LIQUID));
                rcClearUnwalkableTriangles(&context, tileCfg.walkableSlopeAngleNotSteep, wVerts, wVertCount, wTris, wTriCount, wTriFlags.data());
                rcRasterizeTriangles(&context, wVerts, wVertCount, wTris, wTriFlags.data(), wTriCount, *tile.m_solid, config.walkableClimb);
            }

            rcFilterLowHangingWalkableObstacles(&context, config.walkableClimb, *tile.m_solid);
            rcFilterLedgeSpans(&context, tileCfg.walkableHeight, tileCfg.walkableClimb, *tile.m_solid);
            rcFilterWalkableLowHeightSpans(&context, tileCfg.walkableHeight, *tile.m_solid);

            if (lTriCount) {
                rcRasterizeTriangles(&context, lVerts, lVertCount, lTris, lTriFlags, lTriCount, *tile.m_solid, config.walkableClimb);
            }

            tile.m_chf = rcAllocCompactHeightfield();

            if (!tile.m_chf || !rcBuildCompactHeightfield(&context, tileCfg.walkableHeight, tileCfg.walkableClimb, *tile.m_solid, *tile.m_chf)
                || !rcErodeWalkableArea(&context, config.walkableRadius, *tile.m_chf) || !rcMedianFilterWalkableArea(&context, *tile.m_chf)
                || !rcBuildDistanceField(&context, *tile.m_chf)
                || !rcBuildRegions(&context, *tile.m_chf, tileCfg.borderSize, tileCfg.minRegionArea, tileCfg.mergeRegionArea)) {
                failed++;
                continue;
            }

            tile.m_cset = rcAllocContourSet();

            if (!tile.m_cset || !rcBuildContours(&context, *tile.m_chf, tileCfg.maxSimplificationError, tileCfg.maxEdgeLen, *tile.m_cset)) {
                failed++;
                continue;
            }

            tile.m_pmesh = rcAllocPolyMesh();

            if (!tile.m_pmesh || !rcBuildPolyMesh(&context, *tile.m_cset, tileCfg.maxVertsPerPoly, *tile.m_pmesh)) {
                failed++;
                continue;
            }

            tile.m_dmesh = rcAllocPolyMeshDetail();

            if (!tile.m_dmesh
                || !rcBuildPolyMeshDetail(&context, *tile.m_pmesh, *tile.m_chf, tileCfg.detailSampleDist, tileCfg.detailSampleMaxError, *tile.m_dmesh)) {
                failed++;
                continue;
            }

            rcFreeHeightField(tile.m_solid);
            tile.m_solid = nullptr;
            rcFreeCompactHeightfield(tile.m_chf);
            tile.m_chf = nullptr;
            rcFreeContourSet(tile.m_cset);
            tile.m_cset = nullptr;

            pmmerge.push_back(tile.m_pmesh);
            dmmerge.push_back(tile.m_dmesh);
        }
    }

    rcPolyMesh* polyMesh = rcAllocPolyMesh();
    rcPolyMeshDetail* polyMeshDetail = rcAllocPolyMeshDetail();

    if (!polyMesh || !polyMeshDetail) {
        rcFreePolyMesh(polyMesh);
        rcFreePolyMeshDetail(polyMeshDetail);
        result.m_message = "Out of memory merging the tile";
        return false;
    }

    rcMergePolyMeshes(&context, pmmerge.data(), static_cast<int32_t>(pmmerge.size()), *polyMesh);
    rcMergePolyMeshDetails(&context, dmmerge.data(), static_cast<int32_t>(dmmerge.size()), *polyMeshDetail);
    tiles.reset();

    for (int32_t i = 0; i < polyMesh->npolys; i++) {
        uint8_t area = polyMesh->areas[i] & NAV_AREA_ALL_MASK;

        if (area) {
            polyMesh->flags[i] = area >= NAV_AREA_MIN_VALUE ? static_cast<uint16_t>(1 << (NAV_AREA_MAX_VALUE - area)) : NavMesh::NAV_GROUND;
        }
    }

    dtNavMeshCreateParams params;
    memset(&params, 0, sizeof(params));
    params.verts = polyMesh->verts;
    params.vertCount = polyMesh->nverts;
    params.polys = polyMesh->polys;
    params.polyAreas = polyMesh->areas;
    params.polyFlags = polyMesh->flags;
    params.polyCount = polyMesh->npolys;
    params.nvp = polyMesh->nvp;
    params.detailMeshes = polyMeshDetail->meshes;
    params.detailVerts = polyMeshDetail->verts;
    params.detailVertsCount = polyMeshDetail->nverts;
    params.detailTris = polyMeshDetail->tris;
    params.detailTriCount = polyMeshDetail->ntris;
    params.offMeshConVerts = meshData.m_offMeshConnections.data();
    params.offMeshConCount = static_cast<int32_t>(meshData.m_offMeshConnections.size() / 6);
    params.offMeshConRad = meshData.m_offMeshRads.data();
    params.offMeshConDir = meshData.m_offMeshDirs.data();
    params.offMeshConAreas = meshData.m_offMeshAreas.data();
    params.offMeshConFlags = meshData.m_offMeshFlags.data();
    params.walkableHeight = baseUnitDim * config.walkableHeight;
    params.walkableRadius = baseUnitDim * config.walkableRadius;
    params.walkableClimb = baseUnitDim * config.walkableClimb;
    params.tileX = static_cast<int32_t>((((bmin[0] + bmax[0]) / 2) - navParams.orig[0]) / kGridSize);
    params.tileY = static_cast<int32_t>((((bmin[2] + bmax[2]) / 2) - navParams.orig[2]) / kGridSize);
    rcVcopy(params.bmin, bmin);
    rcVcopy(params.bmax, bmax);
    params.cs = config.cs;
    params.ch = config.ch;
    params.tileLayer = 0;
    params.buildBvTree = true;
    result.m_polys = params.polyCount;

    unsigned char* navData = nullptr;
    int32_t navDataSize = 0;
    bool ok = false;

    if (params.nvp > DT_VERTS_PER_POLYGON) {
        result.m_message = "Invalid verts per polygon";
    } else if (params.vertCount >= 0xFFFF) {
        result.m_message = "Too many vertices for one tile";
    } else if (!params.vertCount || !params.polyCount) {
        result.m_message = "No walkable polygons on this tile, the file was left unchanged";
        ok = true;
    } else if (!params.detailMeshes || !params.detailVerts || !params.detailTris) {
        result.m_message = "No detail mesh to build the tile";
    } else if (!dtCreateNavMeshData(&params, &navData, &navDataSize)) {
        result.m_message = "dtCreateNavMeshData failed";
    } else {
        ok = true;
    }

    rcFreePolyMesh(polyMesh);
    rcFreePolyMeshDetail(polyMeshDetail);

    if (!navData) {
        return ok;
    }

    dtNavMesh* check = dtAllocNavMesh();
    dtTileRef ref = 0;
    bool fits = check && dtStatusSucceed(check->init(&navParams)) && dtStatusSucceed(check->addTile(navData, navDataSize, 0, 0, &ref)) && ref;

    if (fits) {
        check->removeTile(ref, nullptr, nullptr);
    }

    dtFreeNavMesh(check);

    if (!fits) {
        dtFree(navData);
        result.m_message = "The built tile does not fit the map's navmesh params";
        return false;
    }

    std::string path = Files::MmapTile(job.m_root, job.m_mapId, job.m_gx, job.m_gy);
    std::vector<uint8_t> previous;

    if (Files::Read(path, previous)) {
        std::string backupDirectory = job.m_root + "mmaps/backup";
        std::string backup = backupDirectory + "/" + FileName(path);
        OsCreateDirectory(backupDirectory.c_str(), 1);

        if (!Files::Exists(backup) && !Files::Write(backup, previous.data(), previous.size())) {
            dtFree(navData);
            result.m_message = "Could not back up " + path + ", nothing was written";
            return false;
        }
    }

    MmapTileHeader header = {};
    header.m_magic = NavMesh::kMmapMagic;
    header.m_dtVersion = DT_NAVMESH_VERSION;
    header.m_mmapVersion = NavMesh::kMmapVersion;
    header.m_size = static_cast<uint32_t>(navDataSize);
    header.m_usesLiquids = 1;

    std::vector<uint8_t> out(sizeof(header) + navDataSize);
    memcpy(out.data(), &header, sizeof(header));
    memcpy(out.data() + sizeof(header), navData, navDataSize);
    dtFree(navData);

    if (!Files::Write(path, out.data(), out.size())) {
        result.m_message = "Could not write " + path;
        return false;
    }

    result.m_written = true;
    char text[256];
    snprintf(text, sizeof(text), "Rebuilt %s: %d polygons, %u objects%s", FileName(path).c_str(), params.polyCount, result.m_spawns,
        failed ? ", some sub tiles failed" : "");
    result.m_message = text;
    return true;
}

static void Run(Job& job) {
    auto started = std::chrono::steady_clock::now();
    Result& result = job.m_result;
    int32_t tileX = job.m_gy;
    int32_t tileY = job.m_gx;

    std::vector<uint8_t> paramsData;
    dtNavMeshParams navParams;
    std::string paramsPath = Files::MmapParams(job.m_root, job.m_mapId);

    if (!Files::Read(paramsPath, paramsData) || !ReadArray(paramsData, 0, &navParams, 1)) {
        result.m_message = "No " + paramsPath + ", the map needs its navmesh params first";
        return;
    }

    std::string tilePath = Files::MmapTile(job.m_root, job.m_mapId, job.m_gx, job.m_gy);
    bool bigBaseUnit = UsesBigBaseUnit(tilePath);
    MeshData meshData;

    if (LoadMapPortion(job, tileX, tileY, meshData, SPOT_ENTIRE)) {
        LoadMapPortion(job, tileX + 1, tileY, meshData, SPOT_LEFT);
        LoadMapPortion(job, tileX - 1, tileY, meshData, SPOT_RIGHT);
        LoadMapPortion(job, tileX, tileY + 1, meshData, SPOT_TOP);
        LoadMapPortion(job, tileX, tileY - 1, meshData, SPOT_BOTTOM);
    }

    VMap::TileGeometry geometry;
    std::string vmapError;
    VMap::CollectTileGeometry(job.m_root, job.m_mapId, job.m_gx, job.m_gy, job.m_liquidAreas, geometry, vmapError);
    result.m_spawns = geometry.m_spawns;
    result.m_missingModels = static_cast<uint32_t>(geometry.m_missingModels.size());

    int32_t solidOffset = static_cast<int32_t>(meshData.m_solidVerts.size() / 3);
    meshData.m_solidVerts.insert(meshData.m_solidVerts.end(), geometry.m_solidVerts.begin(), geometry.m_solidVerts.end());

    for (int32_t index : geometry.m_solidTris) {
        meshData.m_solidTris.push_back(index + solidOffset);
    }

    int32_t liquidOffset = static_cast<int32_t>(meshData.m_liquidVerts.size() / 3);
    meshData.m_liquidVerts.insert(meshData.m_liquidVerts.end(), geometry.m_liquidVerts.begin(), geometry.m_liquidVerts.end());

    for (int32_t index : geometry.m_liquidTris) {
        meshData.m_liquidTris.push_back(index + liquidOffset);
    }

    meshData.m_liquidType.insert(meshData.m_liquidType.end(), geometry.m_liquidAreas.begin(), geometry.m_liquidAreas.end());

    if (meshData.m_solidVerts.empty() && meshData.m_liquidVerts.empty() && meshData.m_wadeVerts.empty()) {
        result.m_message = "No terrain or objects on this tile";
        result.m_ok = true;
        return;
    }

    CleanVertices(meshData.m_solidVerts, meshData.m_solidTris);
    CleanVertices(meshData.m_liquidVerts, meshData.m_liquidTris);
    CleanVertices(meshData.m_wadeVerts, meshData.m_wadeTris);

    std::vector<float> allVerts;
    allVerts.insert(allVerts.end(), meshData.m_liquidVerts.begin(), meshData.m_liquidVerts.end());
    allVerts.insert(allVerts.end(), meshData.m_solidVerts.begin(), meshData.m_solidVerts.end());
    allVerts.insert(allVerts.end(), meshData.m_wadeVerts.begin(), meshData.m_wadeVerts.end());

    if (allVerts.empty()) {
        result.m_message = "No terrain or objects on this tile";
        result.m_ok = true;
        return;
    }

    float bmin[3], bmax[3];
    rcCalcBounds(allVerts.data(), static_cast<int32_t>(allVerts.size() / 3), bmin, bmax);
    bmax[0] = (32 - tileX) * kGridSize;
    bmax[2] = (32 - tileY) * kGridSize;
    bmin[0] = bmax[0] - kGridSize;
    bmin[2] = bmax[2] - kGridSize;

    LoadOffMeshConnections(job, tileX, tileY, meshData);
    result.m_ok = BuildMoveMapTile(job, tileX, tileY, meshData, bmin, bmax, navParams, bigBaseUnit, result);

    if (!vmapError.empty()) {
        result.m_message += ", " + vmapError;
    }

    if (result.m_missingModels) {
        result.m_message += ", " + std::to_string(result.m_missingModels) + " spawns had no .vmo";
    }

    result.m_seconds = std::chrono::duration<float>(std::chrono::steady_clock::now() - started).count();
}

static const std::unordered_map<uint32_t, uint8_t>& LiquidAreas() {
    static std::unordered_map<uint32_t, uint8_t> areas;

    if (!areas.empty() || !g_liquidTypeDB.m_records) {
        return areas;
    }

    for (int32_t i = 0; i < g_liquidTypeDB.m_numRecords; i++) {
        const LiquidTypeRec& rec = g_liquidTypeDB.m_records[i];
        uint32_t flags = rec.m_soundBank >= 0 && rec.m_soundBank < 32 ? 1u << rec.m_soundBank : 0;
        uint8_t area = 0;

        if (flags & (MAP_LIQUID_TYPE_WATER | MAP_LIQUID_TYPE_OCEAN)) {
            area = NavMesh::NAV_AREA_WATER;
        } else if (flags & (MAP_LIQUID_TYPE_MAGMA | MAP_LIQUID_TYPE_SLIME)) {
            area = NavMesh::NAV_AREA_MAGMA_SLIME;
        }

        areas[static_cast<uint32_t>(rec.m_id)] = area;
    }

    return areas;
}

static void StartNext() {
    if (s_job || s_queue.empty()) {
        return;
    }

    Request request = s_queue.front();
    s_queue.pop_front();

    auto job = std::make_shared<Job>();
    job->m_mapId = request.m_mapId;
    job->m_gx = request.m_gx;
    job->m_gy = request.m_gy;
    job->m_root = Files::Root();
    job->m_liquidAreas = LiquidAreas();
    job->m_result.m_id = s_nextId++;
    job->m_result.m_mapId = request.m_mapId;
    job->m_result.m_gx = request.m_gx;
    job->m_result.m_gy = request.m_gy;
    s_job = job;

    std::thread([job]() {
        Run(*job);
        job->m_done = true;
    }).detach();
}

void Enqueue(uint32_t mapId, int32_t gx, int32_t gy) {
    if (gx < 0 || gy < 0 || gx > 63 || gy > 63) {
        return;
    }

    for (const Request& request : s_queue) {
        if (request.m_mapId == mapId && request.m_gx == gx && request.m_gy == gy) {
            return;
        }
    }

    s_queue.push_back({ mapId, gx, gy });
    StartNext();
}

void ClearQueue() {
    s_queue.clear();
}

bool Busy() {
    return s_job != nullptr;
}

uint32_t Queued() {
    return static_cast<uint32_t>(s_queue.size());
}

bool Current(uint32_t& mapId, int32_t& gx, int32_t& gy) {
    if (!s_job) {
        return false;
    }

    mapId = s_job->m_mapId;
    gx = s_job->m_gx;
    gy = s_job->m_gy;
    return true;
}

bool Update(Result& finished) {
    if (!s_job || !s_job->m_done) {
        StartNext();
        return false;
    }

    finished = s_job->m_result;
    s_last = finished;
    s_job.reset();
    StartNext();
    return true;
}

const Result& Last() {
    return s_last;
}

}
