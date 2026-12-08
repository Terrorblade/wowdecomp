#include "GameObject.h"
#include "WoW/Source/Object/Object.h"

// STATIC: 0x00AC5C1C
uint32_t CGGameObject::s_mirrorFieldIndex[4] = {
    GAMEOBJECT_FLAGS - OBJECT_END,
    GAMEOBJECT_DYNAMIC - OBJECT_END,
    GAMEOBJECT_BYTES_1 - OBJECT_END,
    GAMEOBJECT_END - OBJECT_END,
};

// VERIFY: 93fc90a3 auto
// OFFSET: 0x004D4300
uint32_t CGGameObject::DescriptorToMirrorOffset(uint32_t offset, uint32_t size, int32_t local, uint32_t base) {
    int32_t total = CGObject::TotalFieldsSaved();

    return (offset & 3) + 4 * (total + CGGameObject::MirrorIndexFromFieldIndex((offset - base) >> 2, (size + 3) >> 2, local));
}

// VERIFY: bd7b79e2 auto
// OFFSET: 0x004F55C0
uint32_t CGGameObject::MirrorIndexFromFieldIndex(uint32_t fieldIndex, uint32_t count, int32_t local) {
    for (uint32_t i = 0; i < 4; i++) {
        if (s_mirrorFieldIndex[i] == fieldIndex) {
            return i;
        }
    }

    return GAMEOBJECT_END - OBJECT_END;
}

// VERIFY: 9a0cff15 auto
// OFFSET: 0x004F55B0
int32_t CGGameObject::TotalFieldsSaved() {
    return CGObject::TotalFieldsSaved() + sizeof(CGGameObject::s_mirrorFieldIndex) / sizeof(CGGameObject::s_mirrorFieldIndex[0]);
}
