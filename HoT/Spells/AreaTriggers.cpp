#include "HoT/Spells/AreaTriggers.h"
#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <unordered_set>
#include "Engine/Source/Os/TimeManager.h"
#include "HoT/Core/Modules.h"
#include "HoT/Net/Handlers.h"
#include "HoT/Net/Opcodes.h"
#include "HoT/Net/Packet.h"
#include "HoT/Spells/RetailVisuals.h"
#include "WoW/Source/Object/ObjectClient/DynamicObject_C.h"
#include "WoW/Source/Object/ObjectClient/Unit_C.h"
#include "WoW/Source/Object/Types.h"
#include "WoW/Source/ObjectMgrClient/ObjectMgrClient.h"

namespace HoT::AreaTriggers {

enum PathType : uint8_t {
    PATH_NONE = 0,
    PATH_SPLINE = 1,
};

static const uint32_t STALE_STATE_MS = 30000;
static const uint32_t PRUNE_INTERVAL_MS = 5000;

struct Entry {
    State m_state;
    uint32_t m_receivedAt;
};

static std::unordered_map<uint64_t, Entry> s_states;
static std::unordered_set<uint64_t> s_started;
static uint32_t s_lastPrune = 0;

static uint32_t Now() {
    return OsGetAsyncTimeMs();
}

static CGDynamicObject_C* FindObject(WOWGUID guid) {
    return static_cast<CGDynamicObject_C*>(ClntObjMgrObjectPtr(guid, TYPE_DYNAMICOBJECT, __FILE__, __LINE__));
}

bool IsAreaTrigger(const CGDynamicObject_C* object) {
    return object && object->m_dynamicObject->m_bytes[0] == DYNAMIC_OBJECT_AREA_TRIGGER;
}

const State* Find(WOWGUID guid) {
    auto found = s_states.find(guid.m_guid);
    return found == s_states.end() ? nullptr : &found->second.m_state;
}

int32_t VisualSpell(const CGDynamicObject_C* object) {
    const State* state = Find(object->m_obj->m_guid);
    return state && state->m_spellForVisuals > 0 ? state->m_spellForVisuals : static_cast<int32_t>(object->m_dynamicObject->m_spellID);
}

// Retail AreaTriggerGetShapeRadius: the starting size of the shape. Retail lerps toward the
// target size with a morph curve, and without one it stays on the start value.
bool ShapeRadius(const State& state, float& radius) {
    radius = 0.0f;

    switch (state.m_shape) {
        case SHAPE_SPHERE:
        case SHAPE_CYLINDER:
            radius = state.m_shapeData[0];
            return true;
        case SHAPE_DISK:
            radius = state.m_shapeData[2];
            return true;
        case SHAPE_BOX:
            radius = std::sqrt(state.m_shapeData[0] * state.m_shapeData[0] + state.m_shapeData[1] * state.m_shapeData[1] + state.m_shapeData[2] * state.m_shapeData[2]);
            return true;
        default:
            return false;
    }
}

// Retail AreaTriggerComputeScale. A model attached with the retail scale-to-trigger flag is
// sized so its bounding radius, or the effect's reference radius when it has one, covers the
// trigger shape. There are no scale curves here, so the curve factor is 1.
float ModelScale(const CGDynamicObject_C* object, float referenceRadius, float modelRadius) {
    float scale = 1.0f;
    float radius = 0.0f;
    const State* state = Find(object->m_obj->m_guid);

    if (state && ShapeRadius(*state, radius)) {
        if (referenceRadius > 0.0f) {
            scale = radius / referenceRadius;
        } else if (modelRadius > 0.0001f) {
            scale = radius / modelRadius;
        }
    }

    return std::max(scale, 0.01f);
}

static bool HasPlayers(const State* state) {
    return state && (state->m_flags & FIELD_HAS_PLAYERS);
}

static int32_t Packet_SMSG_AREA_TRIGGER_UPDATE(void* param, NETMESSAGE msgId, uint32_t time, CDataStore* msg) {
    Net::Packet packet(msg);
    WOWGUID guid{ packet.GetUInt64() };
    uint32_t now = Now();

    Entry entry{};
    State& state = entry.m_state;
    state.m_flags = packet.GetUInt32();
    state.m_spellForVisuals = static_cast<int32_t>(packet.GetUInt32());
    state.m_shape = packet.GetUInt8();

    for (float& value : state.m_shapeData) {
        value = packet.GetFloat();
    }

    state.m_duration = packet.GetInt32();
    state.m_createdAt = now - packet.GetUInt32();
    state.m_timeToTargetScale = packet.GetUInt32();
    state.m_animId = packet.GetInt32();
    state.m_animKitId = packet.GetInt32();
    state.m_decalPropertiesId = packet.GetUInt32();
    state.m_target = WOWGUID{ packet.GetUInt64() };

    if (packet.GetUInt8() == PATH_SPLINE) {
        state.m_timeToTarget = std::max<uint32_t>(packet.GetUInt32(), 1);
        state.m_movementStartedAt = now - packet.GetUInt32();
        uint8_t count = packet.GetUInt8();
        state.m_points.reserve(count);
        state.m_distances.reserve(count);
        float length = 0.0f;

        for (uint8_t i = 0; i < count && packet.CanRead(12); i++) {
            C3Vector point;
            point.x = packet.GetFloat();
            point.y = packet.GetFloat();
            point.z = packet.GetFloat();

            if (!state.m_points.empty()) {
                const C3Vector& last = state.m_points.back();
                float dx = point.x - last.x;
                float dy = point.y - last.y;
                float dz = point.z - last.z;
                length += std::sqrt(dx * dx + dy * dy + dz * dz);
            }

            state.m_points.push_back(point);
            state.m_distances.push_back(length);
        }

        if (state.m_points.size() < 2 || length <= 0.0f) {
            state.m_points.clear();
            state.m_distances.clear();
        }
    }

    entry.m_receivedAt = now;
    auto found = s_states.find(guid.m_guid);
    bool hadPlayers = found != s_states.end() && HasPlayers(&found->second.m_state);
    s_states[guid.m_guid] = std::move(entry);

    if (s_started.count(guid.m_guid) && hadPlayers != HasPlayers(Find(guid))) {
        if (CGDynamicObject_C* object = FindObject(guid)) {
            RetailVisuals::OnAreaTriggerPlayersChanged(object, !hadPlayers);
        }
    }

    return 1;
}

void OnStart(CGDynamicObject_C* object) {
    if (!s_started.insert(object->m_obj->m_guid.m_guid).second) {
        return;
    }

    RetailVisuals::OnAreaTriggerStart(object, VisualSpell(object), HasPlayers(Find(object->m_obj->m_guid)));
}

void OnEnd(CGDynamicObject_C* object, bool destroyed) {
    uint64_t guid = object->m_obj->m_guid.m_guid;

    if (s_started.erase(guid)) {
        RetailVisuals::OnAreaTriggerEnd(object, destroyed);
    }

    s_states.erase(guid);
}

static bool SplinePosition(const State& state, uint32_t now, C3Vector& position, float& facing) {
    uint32_t elapsed = std::min(now - state.m_movementStartedAt, state.m_timeToTarget);
    float distance = state.m_distances.back() * static_cast<float>(elapsed) / static_cast<float>(state.m_timeToTarget);
    size_t index = 1;

    while (index < state.m_distances.size() - 1 && state.m_distances[index] < distance) {
        index++;
    }

    const C3Vector& from = state.m_points[index - 1];
    const C3Vector& to = state.m_points[index];
    float segment = state.m_distances[index] - state.m_distances[index - 1];
    float t = segment > 0.0f ? std::clamp((distance - state.m_distances[index - 1]) / segment, 0.0f, 1.0f) : 1.0f;
    position.x = from.x + (to.x - from.x) * t;
    position.y = from.y + (to.y - from.y) * t;
    position.z = from.z + (to.z - from.z) * t;

    if (segment > 0.0f) {
        facing = std::atan2(to.y - from.y, to.x - from.x);
    }

    return true;
}

void Update(CGDynamicObject_C* object) {
    const State* state = Find(object->m_obj->m_guid);

    if (!state || object->GetTransportGUID()) {
        return;
    }

    C3Vector position = object->m_passenger.m_position;
    float facing = object->m_passenger.m_facing;
    float pathFacing = facing;
    bool moved = false;

    if (state->m_flags & FIELD_ATTACHED) {
        CGUnit_C* target = static_cast<CGUnit_C*>(ClntObjMgrObjectPtr(state->m_target, TYPE_UNIT, __FILE__, __LINE__));

        if (target && !target->GetTransportGUID()) {
            position = target->GetRawPosition();
            pathFacing = target->GetSmoothFacing();
            moved = true;
        }
    } else if (!state->m_points.empty()) {
        moved = SplinePosition(*state, Now(), position, pathFacing);
    }

    if (!moved) {
        return;
    }

    if (!(state->m_flags & FIELD_ABSOLUTE_ORIENTATION) && ((state->m_flags & FIELD_ATTACHED) || (state->m_flags & FIELD_FACE_MOVEMENT_DIR))) {
        facing = pathFacing;
    }

    const C3Vector& current = object->m_passenger.m_position;

    if (current.x == position.x && current.y == position.y && current.z == position.z && object->m_passenger.m_facing == facing) {
        return;
    }

    object->m_passenger.m_position = position;
    object->m_passenger.m_facing = facing;
    object->UpdateWorldObject(0);
}

static void Prune() {
    uint32_t now = Now();

    if (now - s_lastPrune < PRUNE_INTERVAL_MS) {
        return;
    }

    s_lastPrune = now;

    for (auto it = s_states.begin(); it != s_states.end();) {
        if (now - it->second.m_receivedAt > STALE_STATE_MS && !s_started.count(it->first) && !FindObject(WOWGUID{ it->first })) {
            it = s_states.erase(it);
        } else {
            ++it;
        }
    }
}

class AreaTriggersModule : public Module {
    public:
    const char* Name() const override {
        return "AreaTriggers";
    }

    void OnInitializeGlobal() override {
        Net::RegisterWorldHandler(Net::SMSG_AREA_TRIGGER_UPDATE, Packet_SMSG_AREA_TRIGGER_UPDATE);
    }

    void OnDestroyGame() override {
        s_states.clear();
        s_started.clear();
    }

    void OnIdle() override {
        Prune();
    }
};

Module* GetModule() {
    static AreaTriggersModule s_module;
    return &s_module;
}

}
