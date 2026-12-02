#include "HoT/Features/TerrainVariants.h"
#include <string>
#include "Engine/Source/BlizzardCore/SFile2-Core.h"
#include "Engine/Source/Storm/H/storm.h"
#include "HoT/Core/Modules.h"
#include "HoT/Net/Handlers.h"
#include "HoT/Net/Opcodes.h"
#include "HoT/Net/Packet.h"
#include "WoW/Source/DB/DBClient/DBClient.h"
#include "WoW/Source/Ui/MinimapFrame.h"
#include "WoW/Source/WorldClient/Map.h"

namespace HoT::TerrainVariants {

static const uint32_t MAX_NAME = 64;

struct Variant {
    int32_t m_mapId = -1;
    std::string m_directory;
    std::string m_worldMap;
    int32_t m_areaId = 0;
    int32_t m_timeOfDay = -1;
};

static Variant s_variant;
static bool s_reload = false;

static bool IsShown() {
    return s_variant.m_mapId != -1 && s_variant.m_mapId == s_mapId;
}

// Names become file paths.
static bool IsPlainName(const std::string& name) {
    return name.find_first_of("\\/:.") == std::string::npos;
}

void TilePath(int32_t x, int32_t y, char* path, size_t size) {
    if (IsShown() && !s_variant.m_directory.empty()) {
        const char* directory = s_variant.m_directory.c_str();
        SStrPrintf(path, size, "World\\Maps\\%s\\%s_%d_%d.adt", directory, directory, x, y);

        if (SFile::FileExists(path)) {
            return;
        }
    }

    SStrPrintf(path, size, "%s\\%s_%d_%d.adt", CMap::mapPath, CMap::mapName, x, y);
}

bool TakeReload() {
    bool reload = s_reload;
    s_reload = false;
    return reload;
}

const char* MinimapDirectory(int32_t mapId) {
    return IsShown() && mapId == s_variant.m_mapId && !s_variant.m_directory.empty() ? s_variant.m_directory.c_str() : nullptr;
}

const char* WorldMapName(int32_t mapId) {
    return IsShown() && mapId == s_variant.m_mapId && !s_variant.m_worldMap.empty() ? s_variant.m_worldMap.c_str() : nullptr;
}

int32_t AreaId() {
    if (!IsShown() || !s_variant.m_areaId || !g_areaTableDB.GetRecord(s_variant.m_areaId)) {
        return 0;
    }

    return s_variant.m_areaId;
}

int32_t TimeOfDay(int32_t mapId) {
    return mapId == s_variant.m_mapId ? s_variant.m_timeOfDay : -1;
}

static int32_t Packet_SMSG_TERRAIN_VARIANT(void* param, NETMESSAGE msgId, uint32_t time, CDataStore* msg) {
    Net::Packet packet(msg);
    Variant variant;
    char name[MAX_NAME];
    variant.m_mapId = packet.GetInt32();
    packet.GetString(name, sizeof(name));
    variant.m_directory = name;
    packet.GetString(name, sizeof(name));
    variant.m_worldMap = name;
    variant.m_areaId = packet.GetInt32();
    variant.m_timeOfDay = packet.GetInt32();

    if (!IsPlainName(variant.m_directory) || !IsPlainName(variant.m_worldMap)) {
        return 1;
    }

    std::string shown = IsShown() ? s_variant.m_directory : std::string();
    int32_t shownArea = AreaId();
    s_variant = variant;

    if (IsShown() && (shown != s_variant.m_directory || shownArea != AreaId())) {
        s_reload = true;
        MinimapReloadTiles();
    }

    return 1;
}

void OnWorldUnload() {
    if (IsShown()) {
        s_variant = Variant();
    }
}

class TerrainVariantsModule : public Module {
    public:
    const char* Name() const override {
        return "TerrainVariants";
    }

    void OnInitializeGlobal() override {
        Net::RegisterWorldHandler(Net::SMSG_TERRAIN_VARIANT, Packet_SMSG_TERRAIN_VARIANT);
    }

    void OnDestroyGame() override {
        s_variant = Variant();
        s_reload = false;
    }
};

Module* GetModule() {
    static TerrainVariantsModule module;
    return &module;
}

}
