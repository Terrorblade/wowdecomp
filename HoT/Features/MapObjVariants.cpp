#include "HoT/Features/MapObjVariants.h"
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
#include "Engine/Source/Storm/H/storm.h"
#include "HoT/Core/Modules.h"
#include "HoT/Net/Handlers.h"
#include "HoT/Net/Opcodes.h"
#include "HoT/Net/Packet.h"
#include "WoW/Source/WorldClient/CMapBaseObjLink.h"
#include "WoW/Source/WorldClient/DayNight.h"
#include "WoW/Source/WorldClient/DayNight__DNInfo.h"
#include "WoW/Source/WorldClient/Map.h"
#include "WoW/Source/WorldClient/MapDoodadDef.h"
#include "WoW/Source/WorldClient/MapObj.h"
#include "WoW/Source/WorldClient/MapObjDef.h"

namespace HoT::MapObjVariants {

static const uint32_t MAX_FILE_NAME = 260;

struct Placement {
    std::string m_original;
    std::string m_current;
};

static int32_t s_variantMapId = -1;
static std::unordered_map<uint32_t, std::string> s_variants;
// ADT placements created on the current map, by uniqueId.
static std::unordered_map<uint32_t, Placement> s_placements;

static const std::string* FindVariant(uint32_t uniqueId) {
    if (s_variantMapId != s_mapId) {
        return nullptr;
    }

    auto it = s_variants.find(uniqueId);

    if (it == s_variants.end() || it->second.empty()) {
        return nullptr;
    }

    return &it->second;
}

const char* Resolve(uint32_t uniqueId, const char* fileName) {
    Placement& placement = s_placements[uniqueId];
    placement.m_original = fileName;
    const std::string* variant = FindVariant(uniqueId);
    placement.m_current = variant ? *variant : placement.m_original;
    return placement.m_current.c_str();
}

// The placement's own WMO doodads are keyed by its uniqueId + 1 and may only be linked to chunks.
static void PurgeOwnDoodads(CMapObjDef* mapObjDef) {
    CMapObj* mapObj = mapObjDef->m_owner;
    HASHKEY_DWORD key = { mapObjDef->m_hashval + 1 };

    for (int32_t doodadRef = 0; doodadRef < mapObj->m_doodadDefCount; doodadRef++) {
        CMapDoodadDef* doodad = CMap::doodadDefHash.Ptr(static_cast<uint32_t>(doodadRef), key);

        if (!doodad) {
            continue;
        }

        for (CMapBaseObjLink* link = doodad->m_parentLinkList.Head(); link;) {
            CMapBaseObjLink* next = doodad->m_parentLinkList.Next(link);
            CMap::FreeBaseObjLink(link);
            link = next;
        }

        CMapDoodadDef::Purge(doodad);
    }
}

// CMap::PurgeMapObjDef without freeing the def, then a new owner that PrepareMapObjDefs builds next frame.
static void SwapFile(CMapObjDef* mapObjDef, const std::string& fileName) {
    if (mapObjDef->m_owner) {
        PurgeOwnDoodads(mapObjDef);
    }

    for (CMapBaseObjLink* link = mapObjDef->m_mapObjDefGroupLinkList.Head(); link;) {
        CMapBaseObjLink* next = mapObjDef->m_mapObjDefGroupLinkList.Next(link);
        CMapObjDefGroup* mapObjDefGroup = static_cast<CMapObjDefGroup*>(link->m_owner);
        CMap::FreeBaseObjLink(link);
        CMap::PurgeMapObjDefGroup(mapObjDefGroup);
        link = next;
    }

    if (mapObjDef->m_defGroups.m_count == 0xFFFFFFFF) {
        mapObjDef->m_defGroups.m_dynamic.m_count = 0;
    } else {
        mapObjDef->m_defGroups.m_count = 0;
    }

    for (uint32_t i = 0; i < mapObjDef->m_lightsArray.m_count; i++) {
        if (mapObjDef->m_lightsArray.m_data[i]) {
            CMap::DestroyLight(mapObjDef->m_lightsArray.m_data[i]);
        }
    }

    mapObjDef->m_lightsArray.m_count = 0;

    if (mapObjDef->m_owner) {
        CMapObj::Delete(mapObjDef->m_owner);
    }

    mapObjDef->m_owner = CMapObj::Create(const_cast<char*>(fileName.c_str()));
    mapObjDef->m_flags = static_cast<MapObjFlag>(mapObjDef->m_flags & ~MAPOBJ_FLAG_PREPARED);

    DayNight::DNInfo* info = DayNight::GetInfo();

    if (info->m_interiorMapObjDef == mapObjDef) {
        info->m_interiorMapObjDef = nullptr;
        info->m_interiorFogBlend = 0.0f;
        info->m_interiorGroups.m_count = 0;
    }

    CMap::InvalidateMapObjDefQueries();
}

static void Apply(uint32_t uniqueId) {
    auto it = s_placements.find(uniqueId);

    if (it == s_placements.end()) {
        return;
    }

    CMapObjDef* mapObjDef = CMap::mapObjDefHash.Ptr(uniqueId, CMap::s_mapObjDefHashKey);

    if (!mapObjDef) {
        s_placements.erase(it);
        return;
    }

    const std::string* variant = FindVariant(uniqueId);
    const std::string& wanted = variant ? *variant : it->second.m_original;

    if (SStrCmpI(wanted.c_str(), it->second.m_current.c_str(), STORM_MAX_STR) == 0) {
        return;
    }

    it->second.m_current = wanted;
    SwapFile(mapObjDef, it->second.m_current);
}

static int32_t Packet_SMSG_MAP_OBJ_VARIANTS(void* param, NETMESSAGE msgId, uint32_t time, CDataStore* msg) {
    Net::Packet packet(msg);
    int32_t mapId = packet.GetInt32();
    uint32_t count = packet.ClampCount(packet.GetUInt32(), 5);

    std::unordered_map<uint32_t, std::string> variants;
    char fileName[MAX_FILE_NAME];

    for (uint32_t i = 0; i < count; i++) {
        uint32_t uniqueId = packet.GetUInt32();
        packet.GetString(fileName, sizeof(fileName));
        variants[uniqueId] = fileName;
    }

    std::vector<uint32_t> changed;

    if (s_variantMapId == s_mapId) {
        for (const auto& variant : s_variants) {
            changed.push_back(variant.first);
        }
    }

    s_variantMapId = mapId;
    s_variants = std::move(variants);

    if (s_variantMapId == s_mapId) {
        for (const auto& variant : s_variants) {
            changed.push_back(variant.first);
        }
    }

    for (uint32_t uniqueId : changed) {
        Apply(uniqueId);
    }

    return 1;
}

void OnWorldUnload() {
    s_placements.clear();

    if (s_variantMapId == s_mapId) {
        s_variantMapId = -1;
        s_variants.clear();
    }
}

class MapObjVariantsModule : public Module {
    public:
    const char* Name() const override {
        return "MapObjVariants";
    }

    void OnInitializeGlobal() override {
        Net::RegisterWorldHandler(Net::SMSG_MAP_OBJ_VARIANTS, Packet_SMSG_MAP_OBJ_VARIANTS);
    }

    void OnDestroyGame() override {
        s_variantMapId = -1;
        s_variants.clear();
        s_placements.clear();
    }
};

Module* GetModule() {
    static MapObjVariantsModule module;
    return &module;
}

}
