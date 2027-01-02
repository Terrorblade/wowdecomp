#include "MapObjRead.h"
#include "Engine/Source/Tempest/NTempest.h"
#include "Engine/Source/Tempest/C3Ray.h"
#include "WoW/Common/AaBsp.h"
#include "Engine/Source/Storm/H/storm.h"
#include "Engine/Source/ShaderEffect/ShaderEffect.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>
#include <vector>
#include "WoW/Source/WorldClient/Types.h"
#include "WoW/Source/WorldClient/DayNight.h"
#include "Engine/Source/Services/AsyncFile.h"
#include "Engine/Source/BlizzardCore/SFile2-Core.h"
#include "HoT/Core/Log.h"
#include "HoT/Models/FileDataId.h"
#include "WoW/Source/DB/DBClient/DBClient.h"
#include "WoW/Source/WorldClient/Map.h"
#include "WoW/Source/WorldClient/MapObj.h"
#include "WoW/Source/WorldClient/MapObjGroup.h"

// STATIC: 0x00ADFC4C
TSList<CMapObj, TSGetExplicitLink<CMapObj> > CMapObj::s_asyncLoadQueue = TSExplicitList<CMapObj, offsetof(CMapObj, m_asyncLoadLink)>();

// STATIC: 0x00ADFC58
TSList<CMapObjGroup, TSGetExplicitLink<CMapObjGroup> > CMapObj::s_loadedGroups = TSExplicitList<CMapObjGroup, offsetof(CMapObjGroup, m_asyncLoadLink)>();

struct SMOGroupChunks {
    enum CHUNK : uint32_t {
        MOPY,
        MPY2,
        MOVI,
        MOVX,
        MOVT,
        MONR,
        MOTV,
        MOTV2,
        MOBA,
        MOLR,
        MODR,
        MOBN,
        MOBR,
        MOCV,
        MOCV2,
        MLIQ,
        MORI,
        MORB,
        MDAL,
        NUM_CHUNKS,
    };

    uint8_t* m_data[NUM_CHUNKS];
    uint32_t m_size[NUM_CHUNKS];
};

namespace {

constexpr uint32_t WmoTag(const char (&name)[5]) {
    return (static_cast<uint32_t>(static_cast<uint8_t>(name[0])) << 24) | (static_cast<uint32_t>(static_cast<uint8_t>(name[1])) << 16) | (static_cast<uint32_t>(static_cast<uint8_t>(name[2])) << 8) | static_cast<uint32_t>(static_cast<uint8_t>(name[3]));
}

enum ROOT_CHUNK : uint32_t {
    ROOT_MOHD,
    ROOT_MOTX,
    ROOT_MOMT,
    ROOT_MOGN,
    ROOT_MOGI,
    ROOT_MOSB,
    ROOT_MOSI,
    ROOT_MOPV,
    ROOT_MOPT,
    ROOT_MOPR,
    ROOT_MOVV,
    ROOT_MOVB,
    ROOT_MOLT,
    ROOT_MODS,
    ROOT_MODN,
    ROOT_MODI,
    ROOT_MODD,
    ROOT_MFOG,
    ROOT_MCVP,
    ROOT_GFID,
    ROOT_MNLD,
    ROOT_MDDI,
    ROOT_MAVG,
    ROOT_MAVD,
    ROOT_MOUV,
    NUM_ROOT_CHUNKS,
};

constexpr uint32_t s_rootTokens[NUM_ROOT_CHUNKS] = {
    WmoTag("MOHD"), WmoTag("MOTX"), WmoTag("MOMT"), WmoTag("MOGN"), WmoTag("MOGI"),
    WmoTag("MOSB"), WmoTag("MOSI"), WmoTag("MOPV"), WmoTag("MOPT"), WmoTag("MOPR"),
    WmoTag("MOVV"), WmoTag("MOVB"), WmoTag("MOLT"), WmoTag("MODS"), WmoTag("MODN"),
    WmoTag("MODI"), WmoTag("MODD"), WmoTag("MFOG"), WmoTag("MCVP"), WmoTag("GFID"),
    WmoTag("MNLD"), WmoTag("MDDI"), WmoTag("MAVG"), WmoTag("MAVD"), WmoTag("MOUV"),
};

constexpr uint32_t s_groupTokens[SMOGroupChunks::NUM_CHUNKS] = {
    WmoTag("MOPY"), WmoTag("MPY2"), WmoTag("MOVI"), WmoTag("MOVX"), WmoTag("MOVT"),
    WmoTag("MONR"), WmoTag("MOTV"), 0, WmoTag("MOBA"), WmoTag("MOLR"),
    WmoTag("MODR"), WmoTag("MOBN"), WmoTag("MOBR"), WmoTag("MOCV"), 0,
    WmoTag("MLIQ"), WmoTag("MORI"), WmoTag("MORB"), WmoTag("MDAL"),
};

constexpr uint8_t MOBA_LARGE_MATERIAL = 0x2;
constexpr uint32_t GROUP_HEADER_OFFSET = 20;
constexpr uint32_t MNLD_RECORD_SIZE = 0xB8;
constexpr uint32_t MNLD_TYPE_POINT = 0;
constexpr uint32_t MNLD_ANIMATE_OUTER_COLOR = 0x1;
constexpr uint32_t AMBIENT_VOLUME_SIZE = 0x30;
constexpr uint32_t AMBIENT_VOLUME_COLOR = 0x14;
constexpr uint32_t AMBIENT_VOLUME_DOODAD_SET = 0x24;
constexpr uint32_t MODD_KEEP_AMBIENT = 0x08000000;
constexpr uint32_t MODD_ADD_AMBIENT = 0x10000000;
constexpr uint32_t MODD_NO_DIRECT = 0x80000000;

char s_emptyName[1] = { 0 };
SMOHeader s_emptyHeader = {};
SMOGroupHeader s_emptyGroupHeader = {};
SMOFog s_defaultFog = {};

template <class Fn>
void WalkWmoChunks(uint8_t* begin, uint8_t* end, Fn&& fn) {
    uint8_t* cursor = begin;

    while (cursor && cursor <= end && static_cast<size_t>(end - cursor) >= 8) {
        uint32_t token;
        uint32_t size;
        memcpy(&token, cursor, 4);
        memcpy(&size, cursor + 4, 4);
        uint8_t* data = cursor + 8;

        if (size > static_cast<size_t>(end - data)) {
            break;
        }

        fn(token, data, size);
        cursor = data + size;
    }
}

// Modern pixel shaders fold onto the client's effect of the same layer family.
uint32_t NativeShader(uint32_t shader) {
    if (shader < CMapObj::SHADER_COUNT) {
        return shader;
    }

    switch (shader) {
        case 7:
        case 9:
        case 13:
        case 15:
        case 18:
        case 19:
        case 20:
            return CMapObj::COMPOSITE;

        case 11:
        case 12:
        case 17:
            return CMapObj::ENVIRONMENT_METAL;

        default:
            return CMapObj::DIFFUSE;
    }
}

class NameTable {
    public:
    std::vector<char> m_names = std::vector<char>(1, '\0');
    std::unordered_map<uint32_t, uint32_t> m_offsets;
    uint32_t m_unresolved = 0;

    uint32_t AddTexture(uint32_t fileDataId) {
        return this->Add(fileDataId, fileDataId ? HoT::Models::Fdid::ResolveTexture(fileDataId) : nullptr);
    }

    uint32_t AddModel(uint32_t fileDataId) {
        return this->Add(fileDataId, fileDataId ? HoT::Models::Fdid::ResolveModel(fileDataId) : nullptr);
    }

    private:
    uint32_t Add(uint32_t fileDataId, const char* name) {
        if (!fileDataId) {
            return 0;
        }

        auto it = this->m_offsets.find(fileDataId);

        if (it != this->m_offsets.end()) {
            return it->second;
        }

        uint32_t offset = 0;

        if (name && *name) {
            offset = static_cast<uint32_t>(this->m_names.size());
            this->m_names.insert(this->m_names.end(), name, name + strlen(name) + 1);
        } else {
            this->m_unresolved++;
        }

        this->m_offsets.emplace(fileDataId, offset);
        return offset;
    }
};

// Modern roots ship raw vertex color and only rewrite the alpha past the transparent batches.
void NormalizeColorVertexAlpha(CMapObjGroup* group) {
    // HoT: like retail GetTransColorEnd, the furthest vertex any transparent batch reaches, or all of them for flag 0x400.
    uint32_t firstExterior = 0;

    if (group->m_transparencyBatchesCount && (group->m_flags & CMapObjGroup::F_UNKNOWN_0x400)) {
        firstExterior = static_cast<uint32_t>(group->m_vertexListCount);
    } else {
        for (uint32_t i = 0; i < group->m_transparencyBatchesCount; i++) {
            uint32_t end = static_cast<uint32_t>(group->m_batchList[i].m_vertexEnd) + 1;
            firstExterior = end > firstExterior ? end : firstExterior;
        }
    }

    uint8_t alpha = (group->m_flags & CMapObjGroup::F_EXTERIOR) ? 0xFF : 0x00;

    for (uint32_t i = firstExterior; i < static_cast<uint32_t>(group->m_colorVertexListSize); i++) {
        group->m_colorVertexList[i].a = alpha;
    }
}

struct BakedLight {
    C3Vector m_position;
    float m_attenStart;
    float m_attenEnd;
    float m_blendEnd;
    float m_inner[3];
    float m_outer[3];
};

float ReadRecordFloat(const uint8_t* record, uint32_t offset) {
    float value;
    memcpy(&value, record + offset, sizeof(value));
    return value;
}

uint32_t ReadRecordU32(const uint8_t* record, uint32_t offset) {
    uint32_t value;
    memcpy(&value, record + offset, sizeof(value));
    return value;
}

void ReadLightColor(const uint8_t* bgra, float intensity, float out[3]) {
    out[0] = bgra[2] / 255.0f * intensity;
    out[1] = bgra[1] / 255.0f * intensity;
    out[2] = bgra[0] / 255.0f * intensity;
}

float BoxDistanceSquared(const CAaBox& box, const C3Vector& point) {
    float dx = point.x < box.b.x ? box.b.x - point.x : (point.x > box.t.x ? point.x - box.t.x : 0.0f);
    float dy = point.y < box.b.y ? box.b.y - point.y : (point.y > box.t.y ? point.y - box.t.y : 0.0f);
    float dz = point.z < box.b.z ? box.b.z - point.z : (point.z > box.t.z ? point.z - box.t.z : 0.0f);
    return dx * dx + dy * dy + dz * dz;
}

// HoT: retail lights these roots with MNLD point lights at runtime and bakes little into MOCV or the doodad colors.
// The lights are baked in here the way the retail shader adds them, sqrt(C * C + light), on top of the stock lighting.
std::vector<BakedLight> CollectNewLights(const CMapObj* mapObj, const CAaBox* bounds) {
    std::vector<BakedLight> lights;

    for (uint32_t i = 0; i < mapObj->m_newLightCount; i++) {
        const uint8_t* record = mapObj->m_newLights + i * MNLD_RECORD_SIZE;

        if (ReadRecordU32(record, 0x00) != MNLD_TYPE_POINT) {
            continue;
        }

        bool gradient = (ReadRecordU32(record, 0x08) & MNLD_ANIMATE_OUTER_COLOR) != 0;
        float intensity = ReadRecordFloat(record, 0x34);
        BakedLight light;
        light.m_position = C3Vector(ReadRecordFloat(record, 0x14), ReadRecordFloat(record, 0x18), ReadRecordFloat(record, 0x1C));
        light.m_attenEnd = ReadRecordFloat(record, 0x30);
        light.m_attenStart = gradient ? ReadRecordFloat(record, 0x3C) : ReadRecordFloat(record, 0x2C);
        light.m_blendEnd = gradient ? ReadRecordFloat(record, 0x40) : light.m_attenEnd;
        ReadLightColor(record + 0x10, intensity, light.m_inner);
        ReadLightColor(gradient ? record + 0x38 : record + 0x10, intensity, light.m_outer);

        if (!(light.m_attenEnd > 0.0f) || !std::isfinite(light.m_attenEnd) || !std::isfinite(intensity)) {
            continue;
        }

        if (bounds && BoxDistanceSquared(*bounds, light.m_position) >= light.m_attenEnd * light.m_attenEnd) {
            continue;
        }

        lights.push_back(light);
    }

    return lights;
}

// Without a normal the point is lit from every side at the average hemisphere facing.
bool GatherNewLights(const std::vector<BakedLight>& lights, const C3Vector& position, const C3Vector* normal, float sum[3]) {
    sum[0] = 0.0f;
    sum[1] = 0.0f;
    sum[2] = 0.0f;

    for (const BakedLight& light : lights) {
        float dx = light.m_position.x - position.x;
        float dy = light.m_position.y - position.y;
        float dz = light.m_position.z - position.z;
        float distanceSquared = dx * dx + dy * dy + dz * dz;

        if (distanceSquared >= light.m_attenEnd * light.m_attenEnd || distanceSquared <= 0.0f) {
            continue;
        }

        float distance = std::sqrt(distanceSquared);
        float facing = normal ? (dx * normal->x + dy * normal->y + dz * normal->z) / distance : 0.5f;

        if (facing <= 0.0f) {
            continue;
        }

        float span = light.m_attenEnd - light.m_attenStart;
        float attenuation = span > 0.0f ? 1.0f - std::clamp((distance - light.m_attenStart) / span, 0.0f, 1.0f) : (distance <= light.m_attenStart ? 1.0f : 0.0f);
        float blendSpan = light.m_attenStart - light.m_blendEnd;
        float blend = blendSpan != 0.0f ? std::clamp((distance - light.m_blendEnd) / blendSpan, 0.0f, 1.0f) : (distance <= light.m_attenStart ? 1.0f : 0.0f);
        blend = blend * blend * (3.0f - 2.0f * blend);

        for (uint32_t c = 0; c < 3; c++) {
            float lit = attenuation * (light.m_outer[c] + (light.m_inner[c] - light.m_outer[c]) * blend);
            sum[c] += lit * lit * facing;
        }
    }

    return sum[0] > 0.0f || sum[1] > 0.0f || sum[2] > 0.0f;
}

void BakeNewLights(CMapObjGroup* group) {
    CMapObj* parent = group->m_parent;
    uint32_t vertexCount = static_cast<uint32_t>(group->m_vertexListCount);
    vertexCount = std::min(vertexCount, static_cast<uint32_t>(group->m_colorVertexListSize));
    vertexCount = std::min(vertexCount, static_cast<uint32_t>(group->m_normalListCount));

    if (!parent->m_newLightCount || !group->m_colorVertexList || !group->m_normalList || !vertexCount) {
        return;
    }

    std::vector<BakedLight> lights = CollectNewLights(parent, &group->m_bbox);

    if (lights.empty()) {
        return;
    }

    std::vector<uint8_t> unlit(vertexCount, 0);

    for (uint32_t i = 0; i < static_cast<uint32_t>(group->m_batchListCount); i++) {
        const SMOBatch& batch = group->m_batchList[i];

        if (!(parent->m_materialList[batch.m_texture].m_flags & SMOMaterial::F_UNLIT)) {
            continue;
        }

        for (uint32_t v = batch.m_vertexStart; v <= batch.m_vertexEnd && v < vertexCount; v++) {
            unlit[v] = 1;
        }
    }

    uint32_t ambient = parent->m_header->m_ambColor;
    float ambientColor[3] = { ((ambient >> 16) & 0xFF) / 255.0f, ((ambient >> 8) & 0xFF) / 255.0f, (ambient & 0xFF) / 255.0f };

    for (uint32_t v = 0; v < vertexCount; v++) {
        float sum[3];

        if (unlit[v] || !GatherNewLights(lights, group->m_vertexList[v], &group->m_normalList[v], sum)) {
            continue;
        }

        CImVector& color = group->m_colorVertexList[v];
        uint8_t* channels[3] = { &color.r, &color.g, &color.b };

        // The client draws 2 * MOCV plus the light, so half the retail increase goes into the byte.
        for (uint32_t c = 0; c < 3; c++) {
            float base = *channels[c] / 255.0f;
            float current = ambientColor[c] + 2.0f * base;
            float target = std::sqrt(current * current + sum[c]);
            float value = base + (target - current) * 0.5f;
            *channels[c] = static_cast<uint8_t>(std::min(255.0f, value * 255.0f + 0.5f));
        }
    }
}

// Retail takes the interior ambient from the first ambient volume of the default doodad set, then MAVD, then MOHD.
CImVector ModernInteriorAmbient(const CMapObj* mapObj, const uint8_t* globals, uint32_t globalsSize, const uint8_t* volumes, uint32_t volumesSize) {
    const uint8_t* pick = nullptr;

    for (uint32_t i = 0; globals && i < globalsSize / AMBIENT_VOLUME_SIZE; i++) {
        const uint8_t* record = globals + i * AMBIENT_VOLUME_SIZE;
        uint16_t doodadSet;
        memcpy(&doodadSet, record + AMBIENT_VOLUME_DOODAD_SET, sizeof(doodadSet));

        if (!pick || doodadSet == 0) {
            pick = record;
        }

        if (doodadSet == 0) {
            break;
        }
    }

    if (!pick && volumes && volumesSize >= AMBIENT_VOLUME_SIZE) {
        pick = volumes;
    }

    CImVector color;

    if (pick) {
        memcpy(&color, pick + AMBIENT_VOLUME_COLOR, sizeof(color));
    } else {
        uint32_t ambient = mapObj->m_header->m_ambColor;
        memcpy(&color, &ambient, sizeof(color));
    }

    return color;
}

// Lights one modern doodad from its MODD color as read, see PrepareModernDoodadColors.
void LightModernDoodad(SMODoodadDef& def, CImVector base, const float ambientColor[3], float intensity, const std::vector<BakedLight>& lights) {
    float color[3] = { base.r / 255.0f, base.g / 255.0f, base.b / 255.0f };
    bool changed = false;

    if ((def.m_flags & MODD_ADD_AMBIENT) && !(def.m_flags & MODD_KEEP_AMBIENT)) {
        float scale = 0.0f;

        if (!(def.m_flags & MODD_NO_DIRECT)) {
            scale = std::isfinite(intensity) ? std::max(intensity, 1.0f) : 1.0f;
        }

        float brightest = 0.0f;

        for (uint32_t c = 0; c < 3; c++) {
            color[c] = ambientColor[c] + color[c] * scale;
            brightest = std::max(brightest, color[c]);
        }

        if (brightest > 1.0f) {
            for (float& channel : color) {
                channel /= brightest;
            }
        }

        changed = true;
    }

    float sum[3];

    if (GatherNewLights(lights, def.m_position, nullptr, sum)) {
        for (uint32_t c = 0; c < 3; c++) {
            color[c] = std::sqrt(color[c] * color[c] + sum[c]);
        }

        changed = true;
    }

    if (!changed) {
        return;
    }

    uint8_t* channels[3] = { &def.m_color.r, &def.m_color.g, &def.m_color.b };

    for (uint32_t c = 0; c < 3; c++) {
        *channels[c] = static_cast<uint8_t>(std::min(255.0f, color[c] * 255.0f + 0.5f));
    }
}

// HoT: a modern doodad with flag 0x10 is lit by the WMO ambient plus its MODD color scaled by MDDI, where 3.3.5 uses the
// MODD color alone and draws the many black ones pure black. The sum is written back so AdjustLightmap applies retail's
// 0x70 direct floor and 0x60 ambient cap to it, then the MNLD lights near the doodad go on top.
void PrepareModernDoodadColors(CMapObj* mapObj, CImVector ambient, const float* intensities, uint32_t intensityCount) {
    if (!mapObj->m_doodadDefList || mapObj->m_doodadDefCount <= 0) {
        return;
    }

    std::vector<BakedLight> lights = CollectNewLights(mapObj, nullptr);
    float ambientColor[3] = { ambient.r / 255.0f, ambient.g / 255.0f, ambient.b / 255.0f };

    for (int32_t i = 0; i < mapObj->m_doodadDefCount; i++) {
        SMODoodadDef& def = mapObj->m_doodadDefList[i];

        if (mapObj->m_doodadBaseColors) {
            mapObj->m_doodadBaseColors[i] = def.m_color;
        }

        float intensity = static_cast<uint32_t>(i) < intensityCount ? intensities[i] : 1.0f;
        LightModernDoodad(def, def.m_color, ambientColor, intensity, lights);
    }
}

// HoT: like retail UpdateLighting, a group's MDAL color replaces the WMO ambient for the flag 0x10 doodads it references.
void ApplyGroupDoodadAmbient(CMapObjGroup* group, CImVector ambient) {
    CMapObj* mapObj = group->m_parent;

    if (!mapObj->m_doodadBaseColors || !mapObj->m_doodadDefList) {
        return;
    }

    std::vector<BakedLight> lights = CollectNewLights(mapObj, nullptr);
    float ambientColor[3] = { ambient.r / 255.0f, ambient.g / 255.0f, ambient.b / 255.0f };

    for (uint32_t i = 0; i < static_cast<uint32_t>(group->m_doodadRefListCount); i++) {
        uint32_t index = group->m_doodadRefList[i];

        if (index >= static_cast<uint32_t>(mapObj->m_doodadDefCount)) {
            continue;
        }

        SMODoodadDef& def = mapObj->m_doodadDefList[index];

        if (!(def.m_flags & MODD_ADD_AMBIENT) || (def.m_flags & MODD_KEEP_AMBIENT)) {
            continue;
        }

        float intensity = index < mapObj->m_doodadIntensityCount ? mapObj->m_doodadIntensities[index] : 1.0f;
        LightModernDoodad(def, mapObj->m_doodadBaseColors[index], ambientColor, intensity, lights);
    }
}

int16_t BoxFloor(float value) {
    float rounded = std::floor(value);
    return static_cast<int16_t>(rounded < -32768.0f ? -32768.0f : (rounded > 32767.0f ? 32767.0f : rounded));
}

int16_t BoxCeil(float value) {
    float rounded = std::ceil(value);
    return static_cast<int16_t>(rounded < -32768.0f ? -32768.0f : (rounded > 32767.0f ? 32767.0f : rounded));
}

// Modern batches drop the per-batch box, so it is rebuilt from the batch's vertex range.
void RebuildBatchBox(CMapObjGroup* group, SMOBatch& batch) {
    uint32_t start = batch.m_vertexStart;
    uint32_t end = batch.m_vertexEnd;

    if (start > end || end >= static_cast<uint32_t>(group->m_vertexListCount)) {
        CAaBox& box = group->m_bbox;
        batch.m_bx = BoxFloor(box.b.x);
        batch.m_by = BoxFloor(box.b.y);
        batch.m_bz = BoxFloor(box.b.z);
        batch.m_tx = BoxCeil(box.t.x);
        batch.m_ty = BoxCeil(box.t.y);
        batch.m_tz = BoxCeil(box.t.z);
        return;
    }

    C3Vector minimum = group->m_vertexList[start];
    C3Vector maximum = minimum;

    for (uint32_t i = start + 1; i <= end; i++) {
        const C3Vector& vertex = group->m_vertexList[i];
        minimum.x = vertex.x < minimum.x ? vertex.x : minimum.x;
        minimum.y = vertex.y < minimum.y ? vertex.y : minimum.y;
        minimum.z = vertex.z < minimum.z ? vertex.z : minimum.z;
        maximum.x = vertex.x > maximum.x ? vertex.x : maximum.x;
        maximum.y = vertex.y > maximum.y ? vertex.y : maximum.y;
        maximum.z = vertex.z > maximum.z ? vertex.z : maximum.z;
    }

    batch.m_bx = BoxFloor(minimum.x);
    batch.m_by = BoxFloor(minimum.y);
    batch.m_bz = BoxFloor(minimum.z);
    batch.m_tx = BoxCeil(maximum.x);
    batch.m_ty = BoxCeil(maximum.y);
    batch.m_tz = BoxCeil(maximum.z);
}

// Keeps a group's portal range inside MOPR and drops refs to missing groups or to portals without an outline.
void SanitizePortalRefs(CMapObjGroup* group) {
    CMapObj* parent = group->m_parent;
    uint32_t refCount = parent->m_portalRefList ? static_cast<uint32_t>(parent->m_portalRefCount) : 0;
    uint32_t start = static_cast<uint32_t>(group->m_portalStart);
    uint32_t count = static_cast<uint32_t>(group->m_portalCount);

    if (!count || start >= refCount) {
        group->m_portalStart = 0;
        group->m_portalCount = 0;
        return;
    }

    if (count > refCount - start) {
        count = refCount - start;
    }

    SMOPortalRef* refs = &parent->m_portalRefList[start];
    uint32_t kept = 0;

    for (uint32_t i = 0; i < count; i++) {
        if (refs[i].m_portalIndex < static_cast<uint32_t>(parent->m_portalsCount) && parent->m_portalList[refs[i].m_portalIndex].m_count && refs[i].m_groupIndex < static_cast<uint32_t>(parent->m_groupInfoCount)) {
            refs[kept++] = refs[i];
        }
    }

    // The leftover slots stay invalid so a reload of the group drops them again.
    for (uint32_t i = kept; i < count; i++) {
        refs[i].m_portalIndex = 0xFFFF;
    }

    group->m_portalCount = static_cast<int32_t>(kept);
}

// Points BSP children and face refs that fall outside the group at nothing, the collision walk stops there.
void SanitizeBsp(CAaBspNode* nodes, uint32_t nodeCount, uint16_t* faces, uint32_t faceCount, uint32_t polyCount) {
    for (uint32_t i = 0; i < faceCount; i++) {
        if (faces[i] >= polyCount) {
            faces[i] = 0;
        }
    }

    for (uint32_t i = 0; i < nodeCount; i++) {
        CAaBspNode& node = nodes[i];

        if (node.m_negChild != CAaBspNode::Flag_NoChild && (node.m_negChild >= nodeCount || node.m_negChild <= i)) {
            node.m_negChild = CAaBspNode::Flag_NoChild;
        }

        if (node.m_posChild != CAaBspNode::Flag_NoChild && (node.m_posChild >= nodeCount || node.m_posChild <= i)) {
            node.m_posChild = CAaBspNode::Flag_NoChild;
        }

        if (!polyCount || node.m_faceStart >= faceCount) {
            node.m_faceStart = 0;
            node.m_nFaces = 0;
        } else if (node.m_nFaces > faceCount - node.m_faceStart) {
            node.m_nFaces = static_cast<uint16_t>(faceCount - node.m_faceStart);
        }
    }
}

}

// VERIFY: 477d94a9 manual
// OFFSET: 0x007D72D0
void CMapObj::CreateMaterials() {
    for (uint32_t i = 0; i < static_cast<uint32_t>(this->m_materialsCount); i++) {
        this->m_materialList[i].Textures()[SMOMaterial::MAPID_DIFFUSE] = nullptr;
        this->m_materialList[i].Textures()[SMOMaterial::MAPID_ENV] = nullptr;
    }
}

// VERIFY: 12bdf795 manual
// OFFSET: 0x007D7380
void CMapObjGroup::FixColorVertexAlpha() {
    uint32_t firstExterior = this->m_transparencyBatchesCount ? this->m_batchList[this->m_transparencyBatchesCount - 1].m_vertexEnd + 1 : 0;

    for (uint32_t i = 0; i < static_cast<uint32_t>(this->m_colorVertexListSize); i++) {
        CImVector& color = this->m_colorVertexList[i];

        if (i >= firstExterior) {
            uint32_t alpha = color.a;
            uint32_t r = (color.r + ((alpha * color.r) >> 6)) >> 1;
            uint32_t g = (color.g + ((alpha * color.g) >> 6)) >> 1;
            uint32_t b = (color.b + ((alpha * color.b) >> 6)) >> 1;
            color.r = r > 0xFF ? 0xFF : r;
            color.g = g > 0xFF ? 0xFF : g;
            color.b = b > 0xFF ? 0xFF : b;
            color.a = 0xFF;
        } else {
            color.r >>= 1;
            color.g >>= 1;
            color.b >>= 1;
        }
    }
}

// VERIFY: cd3ffadf manual
// OFFSET: 0x007D7470
void CMapObj::Load() {
    // HoT: the root is read by tag so newer files with extra or missing chunks load natively.
    uint8_t* base = static_cast<uint8_t*>(this->m_pWmoData);
    uint32_t fileSize = this->m_wmoFileSize > 0 ? static_cast<uint32_t>(this->m_wmoFileSize) : 0;
    uint32_t offsets[NUM_ROOT_CHUNKS] = {};
    uint32_t sizes[NUM_ROOT_CHUNKS] = {};
    bool present[NUM_ROOT_CHUNKS] = {};

    WalkWmoChunks(base, base + fileSize, [&](uint32_t token, uint8_t* data, uint32_t size) {
        for (uint32_t i = 0; i < NUM_ROOT_CHUNKS; i++) {
            if (token == s_rootTokens[i] && !present[i]) {
                present[i] = true;
                offsets[i] = static_cast<uint32_t>(data - base);
                sizes[i] = size;
                return;
            }
        }
    });

    uint32_t materialsCount = sizes[ROOT_MOMT] / sizeof(SMOMaterial);
    NameTable textures;
    NameTable doodads;
    NameTable skybox;
    bool buildTextures = !present[ROOT_MOTX] && materialsCount;
    bool buildDoodads = !present[ROOT_MODN] && present[ROOT_MODI] && sizes[ROOT_MODD] >= sizeof(SMODoodadDef);
    bool buildSkybox = !present[ROOT_MOSB] && sizes[ROOT_MOSI] >= 4;

    if (buildTextures) {
        SMOMaterial* materials = reinterpret_cast<SMOMaterial*>(base + offsets[ROOT_MOMT]);

        for (uint32_t i = 0; i < materialsCount; i++) {
            materials[i].m_texture1 = textures.AddTexture(materials[i].m_texture1);
            materials[i].m_texture2 = textures.AddTexture(materials[i].m_texture2);
            materials[i].m_texture3 = textures.AddTexture(materials[i].m_texture3);
        }
    }

    if (buildDoodads) {
        uint32_t* fileDataIds = reinterpret_cast<uint32_t*>(base + offsets[ROOT_MODI]);
        uint32_t fileDataIdCount = sizes[ROOT_MODI] / 4;
        SMODoodadDef* defs = reinterpret_cast<SMODoodadDef*>(base + offsets[ROOT_MODD]);
        uint32_t defCount = sizes[ROOT_MODD] / sizeof(SMODoodadDef);

        for (uint32_t i = 0; i < defCount; i++) {
            uint32_t index = defs[i].m_flags & SMODoodadDef::NAME_INDEX_MASK;
            uint32_t offset = index < fileDataIdCount ? doodads.AddModel(fileDataIds[index]) : 0;

            if (offset > SMODoodadDef::NAME_INDEX_MASK) {
                offset = 0;
            }

            defs[i].m_flags = (defs[i].m_flags & ~SMODoodadDef::NAME_INDEX_MASK) | offset;
        }
    }

    uint32_t skyboxOffset = 0;

    if (buildSkybox) {
        uint32_t fileDataId;
        memcpy(&fileDataId, base + offsets[ROOT_MOSI], 4);
        skyboxOffset = skybox.AddModel(fileDataId);
    }

    size_t extraOffset = (static_cast<size_t>(fileSize) + 7) & ~static_cast<size_t>(7);
    size_t textureStart = extraOffset;
    size_t doodadStart = textureStart + (buildTextures ? textures.m_names.size() : 0);
    size_t skyboxStart = doodadStart + (buildDoodads ? doodads.m_names.size() : 0);
    size_t baseColorStart = (skyboxStart + (buildSkybox ? skybox.m_names.size() : 0) + 3) & ~static_cast<size_t>(3);
    uint32_t baseColorCount = (!present[ROOT_MOTX] || present[ROOT_GFID]) ? sizes[ROOT_MODD] / sizeof(SMODoodadDef) : 0;
    size_t totalSize = baseColorCount ? baseColorStart + baseColorCount * sizeof(CImVector) : skyboxStart + (buildSkybox ? skybox.m_names.size() : 0);

    if (totalSize > extraOffset) {
        base = static_cast<uint8_t*>(SMemReAlloc(base, totalSize, __FILE__, __LINE__, 0));
        this->m_pWmoData = base;

        if (buildTextures) {
            memcpy(base + textureStart, textures.m_names.data(), textures.m_names.size());
        }

        if (buildDoodads) {
            memcpy(base + doodadStart, doodads.m_names.data(), doodads.m_names.size());
        }

        if (buildSkybox) {
            memcpy(base + skyboxStart, skybox.m_names.data(), skybox.m_names.size());
        }
    }

    auto chunk = [&](ROOT_CHUNK index) -> uint8_t* {
        return present[index] ? base + offsets[index] : nullptr;
    };

    this->m_modern = !present[ROOT_MOTX] || present[ROOT_GFID];
    this->m_header = sizes[ROOT_MOHD] >= sizeof(SMOHeader) ? reinterpret_cast<SMOHeader*>(chunk(ROOT_MOHD)) : &s_emptyHeader;

    if (buildTextures) {
        this->m_textureNameList = reinterpret_cast<char*>(base + textureStart);
        this->m_texturesSize = static_cast<int32_t>(textures.m_names.size());
    } else if (present[ROOT_MOTX] && sizes[ROOT_MOTX]) {
        this->m_textureNameList = reinterpret_cast<char*>(chunk(ROOT_MOTX));
        this->m_texturesSize = static_cast<int32_t>(sizes[ROOT_MOTX]);
    } else {
        this->m_textureNameList = s_emptyName;
        this->m_texturesSize = 1;
    }

    this->m_materialList = reinterpret_cast<SMOMaterial*>(chunk(ROOT_MOMT));
    this->m_materialsCount = static_cast<int32_t>(materialsCount);

    for (uint32_t i = 0; i < materialsCount; i++) {
        SMOMaterial& material = this->m_materialList[i];
        material.m_shader = NativeShader(material.m_shader);

        if (material.m_texture1 >= static_cast<uint32_t>(this->m_texturesSize)) {
            material.m_texture1 = 0;
        }

        if (material.m_texture2 >= static_cast<uint32_t>(this->m_texturesSize)) {
            material.m_texture2 = 0;
        }

        // HoT: the blend mode goes straight into the render state, so one this client has no entry for is drawn opaque.
        if (material.m_blendMode >= GxBlends_Last) {
            material.m_blendMode = GxBlend_Opaque;
        }
    }

    if (sizes[ROOT_MOGN]) {
        this->m_groupNameList = reinterpret_cast<char*>(chunk(ROOT_MOGN));
        this->m_groupNameSize = static_cast<int32_t>(sizes[ROOT_MOGN]);
    } else {
        this->m_groupNameList = s_emptyName;
        this->m_groupNameSize = 1;
    }

    this->m_groupInfo = reinterpret_cast<SMOGroupInfo*>(chunk(ROOT_MOGI));
    uint32_t groupInfoCount = sizes[ROOT_MOGI] / sizeof(SMOGroupInfo);
    const uint32_t maxGroups = sizeof(this->m_mapObjGroupArray) / sizeof(this->m_mapObjGroupArray[0]);
    this->m_groupInfoCount = static_cast<int32_t>(groupInfoCount > maxGroups ? maxGroups : groupInfoCount);

    if (buildSkybox) {
        this->m_skybox = skyboxOffset ? reinterpret_cast<char*>(base + skyboxStart + skyboxOffset) : nullptr;
    } else {
        this->m_skybox = sizes[ROOT_MOSB] ? reinterpret_cast<char*>(chunk(ROOT_MOSB)) : nullptr;
    }

    if (this->m_skybox && !this->m_skybox[0]) {
        this->m_skybox = nullptr;
    }

    if (!this->m_skybox) {
        for (uint32_t i = 0; i < static_cast<uint32_t>(this->m_groupInfoCount); i++) {
            this->m_groupInfo[i].m_flags &= ~CMapObjGroup::F_USE_SKYBOX;
        }
    }

    this->m_portalVertexList = reinterpret_cast<C3Vector*>(chunk(ROOT_MOPV));
    this->m_planeVertCount = static_cast<int32_t>(sizes[ROOT_MOPV] / sizeof(C3Vector));

    this->m_portalList = reinterpret_cast<SMOPortal*>(chunk(ROOT_MOPT));
    this->m_portalsCount = static_cast<int32_t>(sizes[ROOT_MOPT] / sizeof(SMOPortal));

    for (int32_t i = 0; i < this->m_portalsCount; i++) {
        if (std::isnan(static_cast<double>(this->m_portalList[i].m_plane.d))) {
            this->m_portalList[i].m_plane.n.x = 0.0f;
            this->m_portalList[i].m_plane.n.y = 0.0f;
            this->m_portalList[i].m_plane.n.z = 1.0f;
            this->m_portalList[i].m_plane.d = 800000.0f;
        }

        // HoT: a portal whose vertices run past MOPV is left without an outline instead of reading past the list.
        SMOPortal& portal = this->m_portalList[i];

        if (static_cast<uint32_t>(portal.m_startVertex) + portal.m_count > static_cast<uint32_t>(this->m_planeVertCount)) {
            portal.m_startVertex = 0;
            portal.m_count = 0;
        }
    }

    this->m_portalRefList = reinterpret_cast<SMOPortalRef*>(chunk(ROOT_MOPR));
    this->m_portalRefCount = static_cast<int32_t>(sizes[ROOT_MOPR] / sizeof(SMOPortalRef));

    this->m_visBlockVertList = reinterpret_cast<C3Vector*>(chunk(ROOT_MOVV));
    this->m_visBlockVertCount = static_cast<int32_t>(sizes[ROOT_MOVV] / sizeof(C3Vector));

    this->m_visBlockList = reinterpret_cast<SMOVisibleBlock*>(chunk(ROOT_MOVB));
    this->m_visBlockCount = static_cast<int32_t>(sizes[ROOT_MOVB] / sizeof(SMOVisibleBlock));

    this->m_lightList = reinterpret_cast<SMOLight*>(chunk(ROOT_MOLT));
    this->m_ligtsCount = static_cast<int32_t>(sizes[ROOT_MOLT] / sizeof(SMOLight));

    this->m_newLights = this->m_modern ? chunk(ROOT_MNLD) : nullptr;
    this->m_newLightCount = this->m_newLights ? sizes[ROOT_MNLD] / MNLD_RECORD_SIZE : 0;
    this->m_uvAnims = this->m_modern && materialsCount && sizes[ROOT_MOUV] / (4 * sizeof(float)) >= materialsCount ? reinterpret_cast<const float*>(chunk(ROOT_MOUV)) : nullptr;

    this->m_doodadSetList = reinterpret_cast<SMODoodadSet*>(chunk(ROOT_MODS));
    this->m_doodadSetCount = sizes[ROOT_MODS] / sizeof(SMODoodadSet);

    if (buildDoodads) {
        this->m_doodadNameList = reinterpret_cast<char*>(base + doodadStart);
        this->m_doodadNameSize = static_cast<int32_t>(doodads.m_names.size());
    } else {
        this->m_doodadNameList = reinterpret_cast<char*>(chunk(ROOT_MODN));
        this->m_doodadNameSize = static_cast<int32_t>(sizes[ROOT_MODN]);
    }

    this->m_doodadDefList = reinterpret_cast<SMODoodadDef*>(chunk(ROOT_MODD));
    this->m_doodadDefCount = this->m_doodadNameList ? static_cast<int32_t>(sizes[ROOT_MODD] / sizeof(SMODoodadDef)) : 0;

    if (this->m_modern) {
        CImVector ambient = ModernInteriorAmbient(this, chunk(ROOT_MAVG), sizes[ROOT_MAVG], chunk(ROOT_MAVD), sizes[ROOT_MAVD]);
        const float* intensities = reinterpret_cast<const float*>(chunk(ROOT_MDDI));
        this->m_doodadBaseColors = baseColorCount >= static_cast<uint32_t>(this->m_doodadDefCount) && this->m_doodadDefCount > 0 ? reinterpret_cast<CImVector*>(base + baseColorStart) : nullptr;
        this->m_doodadIntensities = intensities;
        this->m_doodadIntensityCount = intensities ? sizes[ROOT_MDDI] / sizeof(float) : 0;
        PrepareModernDoodadColors(this, ambient, intensities, intensities ? sizes[ROOT_MDDI] / sizeof(float) : 0);
    }

    this->m_fogList = reinterpret_cast<SMOFog*>(chunk(ROOT_MFOG));
    this->m_fogsCount = static_cast<int32_t>(sizes[ROOT_MFOG] / sizeof(SMOFog));

    // HoT: fog 0 is read unconditionally, a root without MFOG gets the empty default that means no WMO fog.
    if (!this->m_fogList || !this->m_fogsCount) {
        this->m_fogList = &s_defaultFog;
        this->m_fogsCount = 1;
    }

    if (present[ROOT_MCVP]) {
        this->m_convexVolumePlanes = reinterpret_cast<C4Plane*>(chunk(ROOT_MCVP));
        this->m_convexVolumePlaneCount = static_cast<int32_t>(sizes[ROOT_MCVP] / sizeof(C4Plane));
    }

    this->m_groupFileIds = reinterpret_cast<uint32_t*>(chunk(ROOT_GFID));
    this->m_groupFileIdCount = sizes[ROOT_GFID] / 4;

    if (textures.m_unresolved || doodads.m_unresolved || skybox.m_unresolved) {
        LOG_WARN << "wmo: " << this->m_wmoName << " left " << textures.m_unresolved << " textures, " << doodads.m_unresolved << " doodads and " << skybox.m_unresolved << " skyboxes unresolved";
    }
}

// VERIFY: 4e3ee2fd auto
// OFFSET: 0x007D7710
void CMapObj::CreateMaterial(uint8_t texture) {
    SMOMaterial& material = this->m_materialList[texture];

    if (material.Textures()[SMOMaterial::MAPID_DIFFUSE]) {
        return;
    }

    const char* texture1 = &this->m_textureNameList[material.m_texture1];
    const char* texture2 = &this->m_textureNameList[material.m_texture2];

    if (!*texture1) {
        texture1 = "createcrappygreentexture.blp";
    }

    if (!CShaderEffect::s_enableShaders) {
        texture2 = "";
    }

    switch (material.m_shader) {
        case CMapObj::ENVIRONMENT:
        case CMapObj::ENVIRONMENT_METAL:
        case CMapObj::COMPOSITE:
            if (*texture2) {
                break;
            }

            material.m_shader = CMapObj::OPAQUE_EFFECT;
            texture2 = nullptr;
            break;

        case CMapObj::DIFFUSE:
        case CMapObj::SPECULAR:
        case CMapObj::METAL:
        case CMapObj::OPAQUE_EFFECT:
            texture2 = nullptr;
            break;

        default:
            break;
    }

    material.Textures()[SMOMaterial::MAPID_DIFFUSE] = CMap::LoadTexture(texture1);

    if (texture2) {
        material.Textures()[SMOMaterial::MAPID_ENV] = CMap::LoadTexture(texture2);
    } else {
        material.Textures()[SMOMaterial::MAPID_ENV] = nullptr;
    }
}

// VERIFY: 03cc8920 manual
// OFFSET: 0x007D78C0
CMapObjGroup* CMapObj::AttenTransVerts(CMapObjGroup* group) {
    group->m_unkLoadedFlag |= CMapObjGroup::TRANS_VERTEX_ATTENUATION_HANDLED;

    // HoT: a group without MOCV has no colors to attenuate.
    if (!group->m_transparencyBatchesCount || !group->m_colorVertexList || !group->m_colorVertexListSize) {
        return group;
    }

    uint32_t vertexEnd = group->m_batchList[group->m_transparencyBatchesCount - 1].m_vertexEnd;

    if (vertexEnd >= static_cast<uint32_t>(group->m_colorVertexListSize)) {
        vertexEnd = static_cast<uint32_t>(group->m_colorVertexListSize) - 1;
    }

    for (uint32_t i = 0; i <= vertexEnd; i++) {
        C3Vector& vert = group->m_vertexList[i];
        CImVector& color = group->m_colorVertexList[i];
        float atten = 0.0f;

        if (group->m_portalCount) {
            uint32_t p;

            for (p = 0; p < static_cast<uint32_t>(group->m_portalCount); p++) {
                SMOPortalRef& ref = this->m_portalRefList[p + group->m_portalStart];
                SMOPortal& portal = this->m_portalList[ref.m_portalIndex];
                C3Vector onPlane = vert;
                float side = portal.m_plane.n.z * vert.z + portal.m_plane.n.y * vert.y + portal.m_plane.n.x * vert.x + portal.m_plane.d;

                if (side > 0.001f) {
                    C3Vector end(vert.x - portal.m_plane.n.x, vert.y - portal.m_plane.n.y, vert.z - portal.m_plane.n.z);
                    NTempest::Intersect(C3Ray::FromStartEnd(vert, end, false), portal.m_plane, nullptr, &onPlane, 0.01f);
                } else if (side < -0.001f) {
                    C3Vector end(portal.m_plane.n.x + vert.x, portal.m_plane.n.y + vert.y, portal.m_plane.n.z + vert.z);
                    NTempest::Intersect(C3Ray::FromStartEnd(vert, end, false), portal.m_plane, nullptr, &onPlane, 0.01f);
                }

                C3Vector* portalVerts = &this->m_portalVertexList[portal.m_startVertex];
                float dist;

                if (NTempest::Intersect(onPlane, portalVerts, portal.m_count, portal.m_plane.n.MajorAxis())) {
                    dist = portal.m_plane.n.z * vert.z + portal.m_plane.n.y * vert.y + portal.m_plane.n.x * vert.x + portal.m_plane.d;

                    if (ref.m_side != 1) {
                        dist = dist * -1.0f;
                    }
                } else {
                    dist = NTempest::DistanceFromPolygonEdge(vert, portalVerts, portal.m_count);
                }

                if (this->m_groupInfo[ref.m_groupIndex].m_flags & CMapObjGroup::F_EXTERIOR_CLASSIFICATION_MASK) {
                    if (dist < 0.0f) {
                        dist = 0.0f;
                    }

                    float weight = 1.0f - dist * 0.15f;

                    if (weight > 0.001f) {
                        atten = weight + atten;
                    }
                } else if (dist > -1.0f && dist < 1.0f) {
                    atten = 0.0f;
                    break;
                }
            }

            if (p == static_cast<uint32_t>(group->m_portalCount)) {
                if (atten <= 0.001f) {
                    atten = 0.0f;
                } else if (atten > 1.0f) {
                    atten = 1.0f;
                }
            }
        }

        color.r = static_cast<uint8_t>(static_cast<int64_t>(atten * (127.0f - color.r) + color.r));
        color.g = static_cast<uint8_t>(static_cast<int64_t>(color.g + (127.0f - color.g) * atten));
        color.b = static_cast<uint8_t>(static_cast<int64_t>(color.b + (127.0f - color.b) * atten));
        color.a = static_cast<uint8_t>(static_cast<int64_t>(atten * 255.0f));
    }

    return group;
}

// VERIFY: 5789fe57 manual
// OFFSET: 0x007D7C30
void CMapObjGroup::CreateOptionalDataPointers(const SMOGroupChunks& chunks) {
    // HoT: optional chunks are taken by presence and the header flags are made to match.
    uint32_t presentFlags = 0;

    if (chunks.m_data[SMOGroupChunks::MOLR]) {
        this->m_lightRefList = reinterpret_cast<uint16_t*>(chunks.m_data[SMOGroupChunks::MOLR]);
        this->m_lightRefListCount = chunks.m_size[SMOGroupChunks::MOLR] >> 1;
        presentFlags |= CMapObjGroup::F_HAS_LIGHT_REFS;

        // HoT: light refs index MOLT directly, so refs past it are dropped.
        uint32_t kept = 0;

        for (uint32_t i = 0; i < static_cast<uint32_t>(this->m_lightRefListCount); i++) {
            if (this->m_lightRefList[i] < static_cast<uint32_t>(this->m_parent->m_ligtsCount)) {
                this->m_lightRefList[kept++] = this->m_lightRefList[i];
            }
        }

        for (uint32_t i = kept; i < static_cast<uint32_t>(this->m_lightRefListCount); i++) {
            this->m_lightRefList[i] = 0xFFFF;
        }

        this->m_lightRefListCount = static_cast<int32_t>(kept);
    }

    if (chunks.m_data[SMOGroupChunks::MODR]) {
        this->m_doodadRefList = reinterpret_cast<uint16_t*>(chunks.m_data[SMOGroupChunks::MODR]);
        this->m_doodadRefListCount = chunks.m_size[SMOGroupChunks::MODR] >> 1;
        presentFlags |= CMapObjGroup::F_HAS_DOODAD_REFS;

        // HoT: an MDAL of -1 means the group keeps the WMO ambient.
        if (this->m_parent->m_modern && chunks.m_data[SMOGroupChunks::MDAL] && chunks.m_size[SMOGroupChunks::MDAL] >= sizeof(CImVector)) {
            uint32_t value;
            memcpy(&value, chunks.m_data[SMOGroupChunks::MDAL], sizeof(value));

            if (value != 0xFFFFFFFF) {
                CImVector ambient;
                memcpy(&ambient, &value, sizeof(ambient));
                ApplyGroupDoodadAmbient(this, ambient);
            }
        }
    }

    if (chunks.m_data[SMOGroupChunks::MOBN] && chunks.m_data[SMOGroupChunks::MOBR] && this->m_indicesCount) {
        CAaBspNode* nodes = reinterpret_cast<CAaBspNode*>(chunks.m_data[SMOGroupChunks::MOBN]);
        uint16_t* faces = reinterpret_cast<uint16_t*>(chunks.m_data[SMOGroupChunks::MOBR]);
        SanitizeBsp(nodes, chunks.m_size[SMOGroupChunks::MOBN] >> 4, faces, chunks.m_size[SMOGroupChunks::MOBR] >> 1, static_cast<uint32_t>(this->m_polyListSize));
        this->m_cAaBspNodePtr1.Set(nodes, chunks.m_size[SMOGroupChunks::MOBN] >> 4, faces, chunks.m_size[SMOGroupChunks::MOBR] >> 1, this->m_bbox);
        presentFlags |= CMapObjGroup::F_HAS_BSP_TREE;
    }

    if (chunks.m_data[SMOGroupChunks::MOCV] && (chunks.m_size[SMOGroupChunks::MOCV] >> 2) >= static_cast<uint32_t>(this->m_vertexListCount)) {
        CMapObj* parent = this->m_parent;
        this->m_colorVertexList = reinterpret_cast<CImVector*>(chunks.m_data[SMOGroupChunks::MOCV]);
        this->m_colorVertexListSize = chunks.m_size[SMOGroupChunks::MOCV] >> 2;
        presentFlags |= CMapObjGroup::F_HAS_VERTEX_COLORS;

        if (!(parent->m_header->m_flags & SMOHeader::NO_VERTEX_ALPHA_FIX)) {
            this->FixColorVertexAlpha();
        } else if (parent->m_modern) {
            NormalizeColorVertexAlpha(this);
        }

        if (parent->m_modern) {
            BakeNewLights(this);
        }
    }

    uint8_t* liquid = chunks.m_data[SMOGroupChunks::MLIQ];
    uint32_t liquidSize = chunks.m_size[SMOGroupChunks::MLIQ];

    if (liquid && liquidSize >= 30) {
        uint32_t* header = reinterpret_cast<uint32_t*>(liquid);
        uint64_t vertexCount = static_cast<uint64_t>(header[0]) * header[1];
        uint64_t tileCount = static_cast<uint64_t>(header[2]) * header[3];

        if (30 + vertexCount * 8 + tileCount <= liquidSize) {
            this->m_liquidVerts.x = header[0];
            this->m_liquidVerts.y = header[1];
            this->m_liquidTiles.x = header[2];
            this->m_liquidTiles.y = header[3];
            this->m_liquidCorner = *reinterpret_cast<C3Vector*>(&header[4]);

            uint16_t materialId = *reinterpret_cast<uint16_t*>(&header[7]);
            uint8_t* data = reinterpret_cast<uint8_t*>(&header[7]) + 2;
            this->m_liquidVertexList = reinterpret_cast<SMOLiquidVert*>(data);
            data += 8 * this->m_liquidVerts.x * this->m_liquidVerts.y;
            this->m_liquidTileList = reinterpret_cast<SMOLTile*>(data);
            this->m_liquidMaterialId = materialId;

            if (!this->m_liquidType) {
                this->m_liquidType = this->GetLiquidType(this->FindLiquidType());
            }

            CMapObjGroup::AllocVertArray(&this->m_liquidVertArray, this->m_liquidVerts.x * this->m_liquidVerts.y);
            this->GenLiquidVerts();
            presentFlags |= CMapObjGroup::F_HAS_LIQUID;
        }
    }

    if (chunks.m_data[SMOGroupChunks::MORI] && chunks.m_size[SMOGroupChunks::MORB] >= 8 * static_cast<uint32_t>(this->m_batchListCount)) {
        this->m_stripIndices = reinterpret_cast<uint16_t*>(chunks.m_data[SMOGroupChunks::MORI]);
        this->m_stripIndexCount = chunks.m_size[SMOGroupChunks::MORI] >> 1;
        this->m_stripBatches = chunks.m_data[SMOGroupChunks::MORB];
        presentFlags |= CMapObjGroup::F_HAS_MORI_MORB;

        if (CMap::s_enableTriangleStrips) {
            for (uint32_t i = 0; i < static_cast<uint32_t>(this->m_batchListCount); i++) {
                this->m_batchList[i].m_indexStart = *reinterpret_cast<uint32_t*>(&this->m_stripBatches[8 * i]);
                this->m_batchList[i].m_indexCount = *reinterpret_cast<uint16_t*>(&this->m_stripBatches[8 * i + 4]);
            }
        }
    }

    if (chunks.m_data[SMOGroupChunks::MOTV2] && (chunks.m_size[SMOGroupChunks::MOTV2] >> 3) >= static_cast<uint32_t>(this->m_vertexListCount)) {
        this->m_textureVertexList2 = reinterpret_cast<C2Vector*>(chunks.m_data[SMOGroupChunks::MOTV2]);
        this->m_textureVertexList2Count = chunks.m_size[SMOGroupChunks::MOTV2] >> 3;
        presentFlags |= CMapObjGroup::F_HAS_SECOND_TEXTURE_COORDS;
    }

    if (chunks.m_data[SMOGroupChunks::MOCV2] && (chunks.m_size[SMOGroupChunks::MOCV2] >> 2) >= static_cast<uint32_t>(this->m_vertexListCount)) {
        this->m_colorVertexListExtra = reinterpret_cast<CImVector*>(chunks.m_data[SMOGroupChunks::MOCV2]);
        this->m_colorVertexListExtraSize = chunks.m_size[SMOGroupChunks::MOCV2] >> 2;
        presentFlags |= CMapObjGroup::F_HAS_EXTRA_COLOR_VERTICES;
    }

    const uint32_t chunkFlags = CMapObjGroup::F_HAS_LIGHT_REFS | CMapObjGroup::F_HAS_DOODAD_REFS | CMapObjGroup::F_HAS_BSP_TREE | CMapObjGroup::F_HAS_VERTEX_COLORS | CMapObjGroup::F_HAS_LIQUID | CMapObjGroup::F_HAS_MORI_MORB | CMapObjGroup::F_HAS_SECOND_TEXTURE_COORDS | CMapObjGroup::F_HAS_EXTRA_COLOR_VERTICES;
    this->m_flags = static_cast<int32_t>((static_cast<uint32_t>(this->m_flags) & ~chunkFlags) | presentFlags);
}

// VERIFY: 182a9a50 manual
// OFFSET: 0x007D7F50
void CMapObjGroup::CreateDataPointers(SIffChunk* dataChunk) {
    // HoT: the group is read by tag, which also covers the newer MPY2, MOVX and large material batches.
    SMOGroupChunks chunks = {};
    uint8_t* base = static_cast<uint8_t*>(this->m_filePtr);

    if (dataChunk && base) {
        // HoT: the MOGP size is ignored like the stock reader does, many tool-made groups get it wrong.
        uint8_t* end = base + static_cast<uint32_t>(this->m_fileSize);

        WalkWmoChunks(reinterpret_cast<uint8_t*>(dataChunk), end, [&](uint32_t token, uint8_t* data, uint32_t size) {
            for (uint32_t i = 0; i < SMOGroupChunks::NUM_CHUNKS; i++) {
                if (token != s_groupTokens[i]) {
                    continue;
                }

                if (chunks.m_data[i]) {
                    if (i == SMOGroupChunks::MOTV && !chunks.m_data[SMOGroupChunks::MOTV2]) {
                        i = SMOGroupChunks::MOTV2;
                    } else if (i == SMOGroupChunks::MOCV && !chunks.m_data[SMOGroupChunks::MOCV2]) {
                        i = SMOGroupChunks::MOCV2;
                    } else {
                        return;
                    }
                }

                chunks.m_data[i] = data;
                chunks.m_size[i] = size;
                return;
            }
        });
    }

    if (chunks.m_data[SMOGroupChunks::MOPY]) {
        this->m_polyList = reinterpret_cast<SMOPoly*>(chunks.m_data[SMOGroupChunks::MOPY]);
        this->m_polyListSize = chunks.m_size[SMOGroupChunks::MOPY] >> 1;
    } else if (chunks.m_data[SMOGroupChunks::MPY2]) {
        uint8_t* data = chunks.m_data[SMOGroupChunks::MPY2];
        uint32_t count = chunks.m_size[SMOGroupChunks::MPY2] >> 2;
        SMOPoly* polys = reinterpret_cast<SMOPoly*>(data);

        for (uint32_t i = 0; i < count; i++) {
            uint16_t flags;
            uint16_t material;
            memcpy(&flags, data + 4 * i, 2);
            memcpy(&material, data + 4 * i + 2, 2);
            polys[i].m_flags = static_cast<uint8_t>(flags);
            polys[i].m_materialId = material < 0xFF ? static_cast<uint8_t>(material) : 0xFF;
        }

        this->m_polyList = polys;
        this->m_polyListSize = static_cast<int32_t>(count);
    }

    if (chunks.m_data[SMOGroupChunks::MOVI]) {
        this->m_indices = reinterpret_cast<uint16_t*>(chunks.m_data[SMOGroupChunks::MOVI]);
        this->m_indicesCount = chunks.m_size[SMOGroupChunks::MOVI] >> 1;
    } else if (chunks.m_data[SMOGroupChunks::MOVX]) {
        uint8_t* data = chunks.m_data[SMOGroupChunks::MOVX];
        uint32_t count = chunks.m_size[SMOGroupChunks::MOVX] >> 2;
        bool narrow = true;

        for (uint32_t i = 0; i < count && narrow; i++) {
            uint32_t index;
            memcpy(&index, data + 4 * i, 4);
            narrow = index <= 0xFFFF;
        }

        if (narrow) {
            uint16_t* indices = reinterpret_cast<uint16_t*>(data);

            for (uint32_t i = 0; i < count; i++) {
                uint32_t index;
                memcpy(&index, data + 4 * i, 4);
                indices[i] = static_cast<uint16_t>(index);
            }

            this->m_indices = indices;
            this->m_indicesCount = static_cast<int32_t>(count);
        } else {
            LOG_WARN << "wmo: " << this->m_parent->m_wmoName << " group " << this->m_wmoGroupId << " needs 32 bit indices and is left without geometry";
        }
    }

    this->m_vertexList = reinterpret_cast<C3Vector*>(chunks.m_data[SMOGroupChunks::MOVT]);
    this->m_vertexListCount = static_cast<int32_t>(chunks.m_size[SMOGroupChunks::MOVT] / sizeof(C3Vector));

    // HoT: an index past MOVT would be read out of the vertex list by collision and by the GPU.
    if (!this->m_vertexList || !this->m_vertexListCount) {
        this->m_vertexListCount = 0;
        this->m_indicesCount = 0;
    }

    for (uint32_t i = 0; i < static_cast<uint32_t>(this->m_indicesCount); i++) {
        if (this->m_indices[i] >= static_cast<uint32_t>(this->m_vertexListCount)) {
            this->m_indices[i] = 0;
        }
    }

    if (static_cast<uint32_t>(this->m_polyListSize) > static_cast<uint32_t>(this->m_indicesCount) / 3) {
        this->m_polyListSize = this->m_indicesCount / 3;
    }

    for (uint32_t i = 0; i < static_cast<uint32_t>(this->m_polyListSize); i++) {
        if (this->m_polyList[i].m_materialId != 0xFF && this->m_polyList[i].m_materialId >= static_cast<uint32_t>(this->m_parent->m_materialsCount)) {
            this->m_polyList[i].m_materialId = 0xFF;
        }
    }

    this->m_normalList = reinterpret_cast<C3Vector*>(chunks.m_data[SMOGroupChunks::MONR]);
    this->m_normalListCount = static_cast<int32_t>(chunks.m_size[SMOGroupChunks::MONR] / sizeof(C3Vector));

    this->m_textureVertexList = reinterpret_cast<C2Vector*>(chunks.m_data[SMOGroupChunks::MOTV]);
    this->m_textureVertexListCount = chunks.m_size[SMOGroupChunks::MOTV] >> 3;

    this->m_batchList = reinterpret_cast<SMOBatch*>(chunks.m_data[SMOGroupChunks::MOBA]);
    this->m_batchListCount = static_cast<int32_t>(chunks.m_size[SMOGroupChunks::MOBA] / sizeof(SMOBatch));

    if (!this->m_indices || !this->m_indicesCount || (this->m_vertexListCount && (this->m_normalListCount < this->m_vertexListCount || this->m_textureVertexListCount < this->m_vertexListCount))) {
        if (this->m_batchListCount) {
            LOG_WARN << "wmo: " << this->m_parent->m_wmoName << " group " << this->m_wmoGroupId << " has batches without indices, normals or uvs and is not drawn";
        }

        this->m_vertexListCount = 0;
        this->m_batchListCount = 0;
    }

    CMapObj* parent = this->m_parent;

    if (!parent->m_materialsCount) {
        this->m_batchListCount = 0;
    }

    for (uint32_t i = 0; i < static_cast<uint32_t>(this->m_batchListCount); i++) {
        SMOBatch& batch = this->m_batchList[i];

        if (parent->m_modern) {
            if (batch.m_flags & MOBA_LARGE_MATERIAL) {
                uint16_t material = static_cast<uint16_t>(batch.m_tz);
                batch.m_texture = material <= 0xFF ? static_cast<uint8_t>(material) : 0;
            }

            RebuildBatchBox(this, batch);
        }

        if (batch.m_texture >= static_cast<uint32_t>(parent->m_materialsCount)) {
            batch.m_texture = 0;
        }

        // HoT: the draw and the vertex color passes trust these ranges, so they are kept inside MOVI and MOVT.
        uint32_t indicesCount = static_cast<uint32_t>(this->m_indicesCount);

        if (batch.m_indexStart >= indicesCount) {
            batch.m_indexStart = 0;
            batch.m_indexCount = 0;
        } else if (batch.m_indexCount > indicesCount - batch.m_indexStart) {
            batch.m_indexCount = static_cast<uint16_t>(indicesCount - batch.m_indexStart);
        }

        uint32_t lastVertex = static_cast<uint32_t>(this->m_vertexListCount) - 1;

        if (batch.m_vertexEnd > lastVertex) {
            batch.m_vertexEnd = static_cast<uint16_t>(lastVertex);
        }

        if (batch.m_vertexStart > batch.m_vertexEnd) {
            batch.m_vertexStart = batch.m_vertexEnd;
        }
    }

    uint32_t batchesLeft = static_cast<uint32_t>(this->m_batchListCount);
    this->m_transparencyBatchesCount = this->m_transparencyBatchesCount < batchesLeft ? this->m_transparencyBatchesCount : static_cast<uint16_t>(batchesLeft);
    batchesLeft -= this->m_transparencyBatchesCount;
    this->m_intBatchCount = this->m_intBatchCount < batchesLeft ? this->m_intBatchCount : static_cast<uint16_t>(batchesLeft);
    batchesLeft -= this->m_intBatchCount;
    this->m_extBatchCount = this->m_extBatchCount < batchesLeft ? this->m_extBatchCount : static_cast<uint16_t>(batchesLeft);

    // HoT: without the vertex color flag a lone MOCV is the second color set, in every layout. Classic groups
    // also take the other optional chunks only where the stock reader would.
    uint32_t flags = static_cast<uint32_t>(this->m_flags);

    if (!(flags & CMapObjGroup::F_HAS_VERTEX_COLORS) && chunks.m_data[SMOGroupChunks::MOCV]) {
        if (flags & CMapObjGroup::F_HAS_EXTRA_COLOR_VERTICES) {
            chunks.m_data[SMOGroupChunks::MOCV2] = chunks.m_data[SMOGroupChunks::MOCV];
            chunks.m_size[SMOGroupChunks::MOCV2] = chunks.m_size[SMOGroupChunks::MOCV];
        }

        chunks.m_data[SMOGroupChunks::MOCV] = nullptr;
    }

    if (!parent->m_modern) {
        const struct {
            uint32_t flag;
            SMOGroupChunks::CHUNK chunk;
        } gates[] = {
            { CMapObjGroup::F_HAS_LIGHT_REFS, SMOGroupChunks::MOLR },
            { CMapObjGroup::F_HAS_DOODAD_REFS, SMOGroupChunks::MODR },
            { CMapObjGroup::F_HAS_BSP_TREE, SMOGroupChunks::MOBN },
            { CMapObjGroup::F_HAS_BSP_TREE, SMOGroupChunks::MOBR },
            { CMapObjGroup::F_HAS_LIQUID, SMOGroupChunks::MLIQ },
            { CMapObjGroup::F_HAS_MORI_MORB, SMOGroupChunks::MORI },
            { CMapObjGroup::F_HAS_MORI_MORB, SMOGroupChunks::MORB },
            { CMapObjGroup::F_HAS_SECOND_TEXTURE_COORDS, SMOGroupChunks::MOTV2 },
            { CMapObjGroup::F_HAS_EXTRA_COLOR_VERTICES, SMOGroupChunks::MOCV2 },
        };

        for (const auto& gate : gates) {
            if (!(flags & gate.flag)) {
                chunks.m_data[gate.chunk] = nullptr;
            }
        }
    }

    this->CreateOptionalDataPointers(chunks);
}

// VERIFY: aea1ef5e manual
// OFFSET: 0x007D8050
void CMapObj::PostloadCallback(void* arg) {
    CMapObj* mapObj = static_cast<CMapObj*>(arg);

    AsyncFileReadDestroyObject(mapObj->m_asyncObject);
    mapObj->m_asyncObject = nullptr;
    mapObj->m_asyncLoadLink.Unlink();
    mapObj->Load();
    mapObj->CreateMaterials();
    mapObj->m_argbColor = *reinterpret_cast<CImVector*>(&mapObj->m_header->m_ambColor);
    mapObj->m_bbox = mapObj->m_header->m_boundingBox;
    mapObj->m_mapObjGroupCount = mapObj->m_groupInfoCount;

    for (uint32_t i = 0; i < static_cast<uint32_t>(mapObj->m_groupInfoCount); i++) {
        mapObj->m_mapObjGroupArray[i] = CMap::AllocMapObjGroup();
    }

    mapObj->m_isGroupLoaded = 1;
}

// VERIFY: 737e6a62 manual
// OFFSET: 0x007D80C0
bool CMapObj::Read(char* fileName) {
    SStrCopy(this->m_wmoName, fileName, sizeof(this->m_wmoName));

    SFileImpl* file = nullptr;

    if (CMap::SafeOpen(fileName, &file)) {
        SStrCopy(this->m_wmoName, fileName, sizeof(this->m_wmoName));
    } else {
        CMap::SafeOpen("world\\wmo\\Dungeon\\test\\missingwmo.wmo", &file);
        SStrCopy(this->m_wmoName, "world\\wmo\\Dungeon\\test\\missingwmo.wmo", STORM_MAX_STR);
    }

    this->m_wmoFileSize = SFileGetFileSize(file, nullptr);
    this->m_pWmoData = SMemAlloc(this->m_wmoFileSize, __FILE__, __LINE__, 0);

    this->m_asyncObject = AsyncFileReadAllocObject();
    this->m_asyncObject->m_file = file;
    this->m_asyncObject->m_userArg = this;
    this->m_asyncObject->m_buffer = this->m_pWmoData;
    this->m_asyncObject->m_size = this->m_wmoFileSize;
    this->m_asyncObject->m_userPostloadCallback = reinterpret_cast<void*>(CMapObj::PostloadCallback);
    this->m_asyncObject->m_priority = 124;
    AsyncFileReadObject(this->m_asyncObject, 0);

    CMapObj::s_asyncLoadQueue.LinkToTail(this);

    return true;
}

// VERIFY: a3a005c2 manual
// OFFSET: 0x007D81C0
void CMapObjGroup::HandleAntiportal() {
    for (uint32_t i = 0; i < static_cast<uint32_t>(this->m_polyListSize); i++) {
        C3Vector* verts[3];
        verts[0] = &this->m_vertexList[this->m_indices[3 * i]];
        verts[1] = &this->m_vertexList[this->m_indices[3 * i + 1]];
        verts[2] = &this->m_vertexList[this->m_indices[3 * i + 2]];

        float height = (verts[1]->z + verts[2]->z + verts[0]->z) * 0.33333334f;
        uint32_t above[3];
        uint32_t count = 0;

        if (height < verts[0]->z) {
            above[count++] = 0;
        }

        if (height < verts[1]->z) {
            above[count++] = 1;
        }

        if (height < verts[2]->z) {
            above[count++] = 2;
        }

        if (count >= 2) {
            CMapObjOccluder* occluder = CMapObj::AllocOccluder();
            occluder->m_start = *verts[above[0]];
            occluder->m_end = *verts[above[1]];
            this->m_occluderList.LinkToTail(occluder);
        }
    }

    this->m_extBatchCount = 0;
    this->m_intBatchCount = 0;
}

// VERIFY: 579978be manual
// OFFSET: 0x007D82E0
void CMapObjGroup::Create() {
    SMOGroupHeader* header = reinterpret_cast<SMOGroupHeader*>(static_cast<uint8_t*>(this->m_filePtr) + GROUP_HEADER_OFFSET);
    SIffChunk* dataChunk = reinterpret_cast<SIffChunk*>(header + 1);
    uint32_t groupToken = 0;

    if (this->m_filePtr && static_cast<uint32_t>(this->m_fileSize) >= GROUP_HEADER_OFFSET + sizeof(SMOGroupHeader)) {
        memcpy(&groupToken, static_cast<uint8_t*>(this->m_filePtr) + GROUP_HEADER_OFFSET - 8, 4);
    }

    // HoT: a group file that is missing or not a group loads empty instead of reading garbage.
    if (groupToken != WmoTag("MOGP")) {
        header = &s_emptyGroupHeader;
        dataChunk = nullptr;
    }

    this->m_parent->m_mapObjGroupList.LinkToTail(this);

    CMapObj* parent = this->m_parent;
    this->m_groupName = header->m_groupName < static_cast<uint32_t>(parent->m_groupNameSize) ? &parent->m_groupNameList[header->m_groupName] : s_emptyName;
    this->m_flags = header->m_flags;

    if (!parent->m_skybox) {
        this->m_flags &= ~CMapObjGroup::F_USE_SKYBOX;
    }

    this->m_bbox = header->m_boundingBox;
    this->m_portalStart = header->m_portalStart;
    this->m_portalCount = header->m_portalCount;
    this->m_transparencyBatchesCount = header->m_transBatchCount;
    this->m_intBatchCount = header->m_intBatchCount;
    this->m_extBatchCount = header->m_extBatchCount;
    memcpy(this->m_fogs, header->m_fogIds, sizeof(this->m_fogs));

    for (uint32_t i = 0; i < 4; i++) {
        if (this->m_fogs[i] >= static_cast<uint32_t>(parent->m_fogsCount)) {
            this->m_fogs[i] = 0;
        }
    }

    SanitizePortalRefs(this);
    this->m_wmoGroupId = header->m_uniqueID;
    this->m_flags2 = header->m_flags2;
    this->m_splitGroupIndex = header->m_splitGroupIndex;
    this->m_nextSplitChild = header->m_nextSplitChild;
    parent->ShareSplitGroupId(this);

    if (parent->m_header->m_flags & SMOHeader::LIQUID_TYPE_IDS) {
        this->m_liquidType = this->GetLiquidType(header->m_groupLiquid);
    } else {
        this->m_liquidType = this->GetLiquidType(header->m_groupLiquid == 15 ? 0 : header->m_groupLiquid + 1);
    }

    // HoT: a liquid id this client has no record for falls back to plain water.
    if (this->m_liquidType && !g_liquidTypeDB.GetRecord(this->m_liquidType)) {
        this->m_liquidType = this->GetLiquidType(1);
    }

    this->CreateDataPointers(dataChunk);

    CMapObj* mapObj = this->m_parent;

    this->m_uvAnimated = false;

    for (uint32_t i = 0; i < static_cast<uint32_t>(this->m_batchListCount); i++) {
        mapObj->CreateMaterial(this->m_batchList[i].m_texture);

        const float* speeds = mapObj->m_uvAnims ? &mapObj->m_uvAnims[4 * this->m_batchList[i].m_texture] : nullptr;
        this->m_uvAnimated |= speeds && (speeds[0] != 0.0f || speeds[1] != 0.0f || speeds[2] != 0.0f || speeds[3] != 0.0f);
    }

    this->m_unkLoadedFlag = (this->m_unkLoadedFlag & ~CMapObjGroup::TRANS_VERTEX_ATTENUATION_HANDLED) | CMapObjGroup::LOADED;

    if (mapObj->m_header->m_flags & SMOHeader::NO_VERTEX_ATTENUATION) {
        this->m_unkLoadedFlag |= CMapObjGroup::TRANS_VERTEX_ATTENUATION_HANDLED;
    }

    if (!SStrCmp(this->m_groupName, "antiportal", STORM_MAX_STR)) {
        this->HandleAntiportal();
    }

    this->m_unkLoadedFlag |= CMapObjGroup::ALL_BATCHES_OPAQUE;

    uint32_t batchCount = this->m_batchListCount;

    if (!batchCount) {
        return;
    }

    this->m_indexMin = 0xFFFFFFFF;
    this->m_indexMax = 0;
    this->m_vertexMin = 0xFFFF;
    this->m_vertexMax = 0;

    for (uint32_t i = 0; i < batchCount; i++) {
        SMOBatch& batch = this->m_batchList[i];

        if (mapObj->m_materialList[batch.m_texture].m_blendMode) {
            this->m_unkLoadedFlag &= ~CMapObjGroup::ALL_BATCHES_OPAQUE;
            break;
        }

        uint32_t indexEnd = batch.m_indexCount + batch.m_indexStart - 1;

        if (this->m_vertexMax < batch.m_vertexEnd) {
            this->m_vertexMax = batch.m_vertexEnd;
        }

        if (this->m_vertexMin > batch.m_vertexStart) {
            this->m_vertexMin = batch.m_vertexStart;
        }

        if (this->m_indexMin > batch.m_indexStart) {
            this->m_indexMin = batch.m_indexStart;
        }

        if (this->m_indexMax < indexEnd) {
            this->m_indexMax = indexEnd;
        }
    }

    for (uint32_t i = 0; i < batchCount; i++) {
        if (mapObj->m_materialList[this->m_batchList[i].m_texture].m_shader == CMapObj::COMPOSITE) {
            this->m_unkLoadedFlag |= CMapObjGroup::EXTENDED_VERTEX_FORMAT;
            return;
        }
    }
}

// VERIFY: 2026a068 auto
// OFFSET: 0x007D8570
void CMapObjGroup::AsyncPostloadCallback(void* arg) {
    CMapObjGroup* group = static_cast<CMapObjGroup*>(arg);
    AsyncFileReadDestroyObject(group->m_asyncObjPtr);
    group->m_asyncObjPtr = nullptr;
    group->m_asyncLoadLink.Unlink();
    group->Create();
}

// VERIFY: 1fdd96d9 manual
// OFFSET: 0x007D85E0
void CMapObj::ReadGroup(uint32_t index, bool preLoad) {
    CMapObjGroup* group = this->m_mapObjGroupArray[index];

    char fileName[256];
    SStrCopy(fileName, this->m_wmoName, sizeof(fileName) - 16);
    char* ext = strrchr(fileName, '.');

    if (!ext) {
        ext = fileName + strlen(fileName);
    }

    SStrPrintf(ext, sizeof(fileName) - (ext - fileName), "_%03d.wmo", index);

    // HoT: a root that lists its groups by FileDataID uses the listed file when it resolves.
    if (index < this->m_groupFileIdCount && this->m_groupFileIds[index]) {
        const char* groupName = HoT::Models::Fdid::ResolveModel(this->m_groupFileIds[index]);

        if (groupName && *groupName && SFile::FileExists(groupName)) {
            SStrCopy(fileName, groupName, sizeof(fileName));
        }
    }

    SFileImpl* file = nullptr;
    CMap::SafeOpen(fileName, &file);

    group->m_fileSize = SFileGetFileSize(file, nullptr);
    group->m_filePtr = SMemAlloc(group->m_fileSize, __FILE__, __LINE__, 0);
    group->m_parent = this;

    if (preLoad) {
        CMap::SafeRead(fileName, file, group->m_filePtr, group->m_fileSize);
        group->Create();
        SFileCloseFile(file);
        return;
    }

    CAsyncObject* object = AsyncFileReadAllocObject();
    object->m_file = file;
    object->m_buffer = group->m_filePtr;
    object->m_size = group->m_fileSize;
    object->m_userArg = group;
    object->m_userPostloadCallback = reinterpret_cast<void*>(CMapObjGroup::AsyncPostloadCallback);
    group->m_asyncObjPtr = object;
    AsyncFileReadObject(object, 0);

    CMapObj::s_loadedGroups.LinkToTail(group);
}
