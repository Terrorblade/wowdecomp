#include "Container.h"
#include "WoW/Source/Object/Item.h"
#include "WoW/Source/Object/Object.h"

// STATIC: 0x00AC48B0
static constexpr bool IsUnsavedContainerField(uint32_t field) {
    return false;
}

static_assert(CountMirrorFields(CONTAINER_FIELD_SLOT_1, CONTAINER_END - 1, IsUnsavedContainerField) == 72, "container mirror fields");
const std::array<uint32_t, 72> CGContainer::s_mirrorFields = BuildMirrorFieldList<72>(ITEM_END, CONTAINER_FIELD_SLOT_1, CONTAINER_END - 1, IsUnsavedContainerField);

// VERIFY: b88982c6 auto
// OFFSET: 0x004F5210
uint32_t CGContainer::GetSavedIndexFromDataIndex(uint32_t index, uint32_t count, int32_t local) {
    for (uint32_t i = 0; i < CGContainer::s_mirrorFields.size(); i++) {
        if (CGContainer::s_mirrorFields[i] == index) {
            return i;
        }
    }

    return CONTAINER_END - ITEM_END;
}

// VERIFY: f16b2571 auto
// OFFSET: 0x004D4280
uint32_t CGContainer::DescriptorToMirrorOffset(uint32_t offset, uint32_t size, int32_t local, uint32_t base) {
    int32_t total = CGItem::TotalFieldsSaved();

    return (offset & 3) + 4 * (total + CGContainer::GetSavedIndexFromDataIndex((offset - base) >> 2, (size + 3) >> 2, local));
}

// VERIFY: cb8dbba0 auto
// OFFSET: 0x004F5200
int32_t CGContainer::TotalFieldsSaved() {
    return CGItem::TotalFieldsSaved() + static_cast<int32_t>(CGContainer::s_mirrorFields.size());
}
