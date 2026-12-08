#include "Item.h"
#include "WoW/Source/Object/Object.h"

// STATIC: 0x00AC47F0
static constexpr bool IsUnsavedItemField(uint32_t field) {
    switch (field) {
        case ITEM_FIELD_CONTAINED:
        case ITEM_FIELD_CONTAINED + 1:
        case ITEM_FIELD_CREATOR:
        case ITEM_FIELD_CREATOR + 1:
        case ITEM_FIELD_GIFTCREATOR:
        case ITEM_FIELD_GIFTCREATOR + 1:
        case ITEM_FIELD_DURATION:
        case ITEM_FIELD_PROPERTY_SEED:
        case ITEM_FIELD_RANDOM_PROPERTIES_ID:
        case ITEM_FIELD_CREATE_PLAYED_TIME:
        case ITEM_FIELD_PAD:
            return true;

        default:
            return false;
    }
}

static_assert(CountMirrorFields(ITEM_FIELD_OWNER, ITEM_FIELD_PAD, IsUnsavedItemField) == 47, "item mirror fields");
const std::array<uint32_t, 47> CGItem::s_mirrorFields = BuildMirrorFieldList<47>(OBJECT_END, ITEM_FIELD_OWNER, ITEM_FIELD_PAD, IsUnsavedItemField);

// VERIFY: a26e03f9 auto
// OFFSET: 0x004F51D0
uint32_t CGItem::GetSavedIndexFromDataIndex(uint32_t index, uint32_t count, int32_t local) {
    for (uint32_t i = 0; i < CGItem::s_mirrorFields.size(); i++) {
        if (CGItem::s_mirrorFields[i] == index) {
            return i;
        }
    }

    return ITEM_END - OBJECT_END;
}

// VERIFY: cd0589de auto
// OFFSET: 0x004D42C0
uint32_t CGItem::DescriptorToMirrorOffset(uint32_t offset, uint32_t size, int32_t local, uint32_t base) {
    int32_t total = CGObject::TotalFieldsSaved();

    return (offset & 3) + 4 * (total + CGItem::GetSavedIndexFromDataIndex((offset - base) >> 2, (size + 3) >> 2, local));
}

// VERIFY: 11b0e3ff auto
// OFFSET: 0x004F51C0
int32_t CGItem::TotalFieldsSaved() {
    return CGObject::TotalFieldsSaved() + static_cast<int32_t>(CGItem::s_mirrorFields.size());
}
