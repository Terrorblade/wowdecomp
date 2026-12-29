#include "HoT/Features/LiquidLevels.h"
#include <algorithm>
#include <cmath>
#include "Engine/Source/Os/TimeManager.h"
#include "HoT/Core/Modules.h"
#include "HoT/Net/Handlers.h"
#include "HoT/Net/Opcodes.h"
#include "HoT/Net/Packet.h"
#include "WoW/Source/LiquidSystem/Liquid.h"
#include "WoW/Source/WorldClient/CChunkLiquid.h"
#include "WoW/Source/WorldClient/Map.h"
#include "WoW/Source/WorldClient/MapArea.h"
#include "WoW/Source/WorldClient/MapChunk.h"

namespace HoT::LiquidLevels {

static const float LEVEL_TOLERANCE = 0.5f;
static const int32_t MAX_LIQUID_VERTS = 81;

struct Movement {
    int32_t m_mapId = -1;
    float m_level = 0.0f;
    float m_from = 0.0f;
    float m_to = 0.0f;
    uint32_t m_startMs = 0;
    uint32_t m_durationMs = 0;
};

static Movement s_movement;
static float s_offset = 0.0f;

static bool IsActive() {
    return s_movement.m_mapId != -1 && s_movement.m_mapId == s_mapId;
}

static float CurrentOffset() {
    uint32_t elapsed = static_cast<uint32_t>(OsGetAsyncTimeMs()) - s_movement.m_startMs;

    if (elapsed >= s_movement.m_durationMs) {
        return s_movement.m_to;
    }

    // Starts and stops gently
    float t = static_cast<float>(elapsed) / static_cast<float>(s_movement.m_durationMs);
    t = t * t * (3.0f - 2.0f * t);
    return s_movement.m_from + (s_movement.m_to - s_movement.m_from) * t;
}

// The shoreline needs no work of its own: the ground hides whatever part of the surface is under it.
static void Place(CChunkLiquid* liquid) {
    if (!liquid->m_vertexData || !liquid->m_owner) {
        return;
    }

    float authored = liquid->m_vertexData->GetHeight(0);

    if (std::fabs(authored - s_movement.m_level) > LEVEL_TOLERANCE) {
        return;
    }

    float height = authored + s_offset;

    if (liquid->m_height.y == height) {
        return;
    }

    liquid->m_height.x = height;
    liquid->m_height.y = height;
    liquid->m_sphere.r = -1.0f;

    int32_t rows = liquid->m_tileEnd.x - liquid->m_tileBegin.x + 1;
    int32_t cols = liquid->m_tileEnd.y - liquid->m_tileBegin.y + 1;
    int32_t count = std::min(rows * cols, MAX_LIQUID_VERTS);

    for (int32_t i = 0; i < count; i++) {
        liquid->m_verts[i].z = liquid->m_vertexData->GetHeight(i) + s_offset - liquid->m_owner->m_topLeftCoords.z;
    }

    // The next draw batches it again with new buffers and bounds
    liquid->Purge();
}

static void PlaceAll() {
    for (CMapArea* area : CMap::m_areaTable) {
        if (!area || area->m_asyncObject) {
            continue;
        }

        for (CMapChunk* chunk : area->m_mapChunks) {
            if (!chunk) {
                continue;
            }

            for (CChunkLiquid* liquid = chunk->m_liquidChunkLinkList.Head(); liquid; liquid = chunk->m_liquidChunkLinkList.Next(liquid)) {
                Place(liquid);
            }
        }
    }
}

void Move(int32_t mapId, float level, float from, float to, uint32_t durationMs) {
    // Another surface may still be displaced
    if (IsActive() && std::fabs(level - s_movement.m_level) > LEVEL_TOLERANCE) {
        s_offset = 0.0f;
        PlaceAll();
    }

    s_movement.m_mapId = mapId;
    s_movement.m_level = level;
    s_movement.m_from = from;
    s_movement.m_to = to;
    s_movement.m_startMs = static_cast<uint32_t>(OsGetAsyncTimeMs());
    s_movement.m_durationMs = durationMs;
}

void Update() {
    if (!IsActive()) {
        return;
    }

    s_offset = CurrentOffset();
    // Every frame, as tiles that load later start at their authored height
    PlaceAll();
}

float Offset(float authoredHeight) {
    return IsActive() && std::fabs(authoredHeight - s_movement.m_level) <= LEVEL_TOLERANCE ? s_offset : 0.0f;
}

void OnWorldUnload() {
    if (IsActive()) {
        s_movement = Movement();
        s_offset = 0.0f;
    }
}

static int32_t Packet_SMSG_LIQUID_LEVEL(void* param, NETMESSAGE msgId, uint32_t time, CDataStore* msg) {
    Net::Packet packet(msg);
    int32_t mapId = packet.GetInt32();
    float level = packet.GetFloat();
    float from = packet.GetFloat();
    float to = packet.GetFloat();
    uint32_t durationMs = packet.GetUInt32();
    Move(mapId, level, from, to, durationMs);
    return 1;
}

class LiquidLevelsModule : public Module {
    public:
    const char* Name() const override {
        return "LiquidLevels";
    }

    void OnInitializeGlobal() override {
        Net::RegisterWorldHandler(Net::SMSG_LIQUID_LEVEL, Packet_SMSG_LIQUID_LEVEL);
    }

    void OnDestroyGame() override {
        s_movement = Movement();
        s_offset = 0.0f;
    }
};

Module* GetModule() {
    static LiquidLevelsModule module;
    return &module;
}

}
