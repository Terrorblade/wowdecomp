#ifndef HOT_SPELLS_AREATRIGGERS_H
#define HOT_SPELLS_AREATRIGGERS_H

#include <cstdint>
#include <vector>
#include "Engine/Source/Tempest/C3Vector.h"
#include "WoW/Source/Object/WGUID.h"

class CGDynamicObject_C;

namespace HoT {
class Module;
}

namespace HoT::AreaTriggers {

enum FieldFlags : uint32_t {
    FIELD_ABSOLUTE_ORIENTATION = 0x0008,
    FIELD_DYNAMIC_SHAPE = 0x0010,
    FIELD_ATTACHED = 0x0020,
    FIELD_FACE_MOVEMENT_DIR = 0x0040,
    FIELD_HAS_PLAYERS = 0x0400,
};

enum Shape : uint8_t {
    SHAPE_SPHERE = 0,
    SHAPE_BOX = 1,
    SHAPE_POLYGON = 3,
    SHAPE_CYLINDER = 4,
    SHAPE_DISK = 5,
    SHAPE_BOUNDED_PLANE = 6,
};

struct State {
    uint32_t m_flags;
    int32_t m_spellForVisuals;
    uint8_t m_shape;
    float m_shapeData[8];
    int32_t m_duration;
    uint32_t m_createdAt;
    uint32_t m_timeToTargetScale;
    int32_t m_animId;
    int32_t m_animKitId;
    uint32_t m_decalPropertiesId;
    WOWGUID m_target;
    std::vector<C3Vector> m_points;
    std::vector<float> m_distances;
    uint32_t m_timeToTarget;
    uint32_t m_movementStartedAt;
};

bool IsAreaTrigger(const CGDynamicObject_C* object);
const State* Find(WOWGUID guid);
int32_t VisualSpell(const CGDynamicObject_C* object);
bool ShapeRadius(const State& state, float& radius);
float ModelScale(const CGDynamicObject_C* object, float referenceRadius, float modelRadius);

void OnStart(CGDynamicObject_C* object);
void OnEnd(CGDynamicObject_C* object, bool destroyed);
void Update(CGDynamicObject_C* object);

Module* GetModule();

}

#endif
