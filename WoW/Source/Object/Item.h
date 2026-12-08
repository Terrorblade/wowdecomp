#ifndef WOW_SOURCE_OBJECT_ITEM_H
#define WOW_SOURCE_OBJECT_ITEM_H

#include <cstddef>
#include <cstdint>
#include "WoW/Common/ItemTypes.h"
#include "WoW/Source/Object/WGUID.h"
#include "WoW/Source/Object/Object.h"

class CGItemData;

class CGItem {
    public:
    static const std::array<uint32_t, 47> s_mirrorFields;

    static uint32_t DescriptorToMirrorOffset(uint32_t offset, uint32_t size, int32_t local, uint32_t base);
    static uint32_t GetSavedIndexFromDataIndex(uint32_t index, uint32_t count, int32_t local);
    static int32_t TotalFieldsSaved();

    /* 0004 */ CGItemData* m_item;
    /* 0008 */ void* m_itemMirror;

    virtual uint32_t GetItemStaticFlags(int32_t a1) = 0;

    int32_t IsUsable() const;
    uint32_t GetEnchantmentId(int32_t slot);
    uint32_t GetEnchantmentDuration(int32_t slot);
    int32_t GetEnchantmentCharges(int32_t slot);
    uint32_t GetDurability() const;
    uint32_t GetMaxDurability() const;
    int32_t GetPetitionSignatures();
};

struct ItemEnchantment {
    /* 0000 */ uint32_t m_id;
    /* 0004 */ uint32_t m_duration;
    /* 0008 */ int16_t m_charges;
    /* 000A */ uint16_t unk_000A;
};

class CGItemData {
    public:
    enum ENCHANTMENT_SLOT : int32_t {
        PERMANENT = 0,
        PETITION = 0,
        TEMPORARY = 1,
        SOCKET_1 = 2,
        SOCKET_2 = 3,
        SOCKET_3 = 4,
        SOCKET_BONUS = 5,
        PRISMATIC = 6,
        RANDOM_PROPERTY_1 = 7,
        RANDOM_PROPERTY_2 = 8,
        RANDOM_PROPERTY_3 = 9,
        RANDOM_PROPERTY_4 = 10,
        RANDOM_PROPERTY_5 = 11,
    };

    static const int32_t NUM_ENCHANTMENTS = 12;
    /* 0000 */ WOWGUID m_itemFieldOwner;
    /* 0008 */ WOWGUID m_itemFieldContained;
    /* 0010 */ WOWGUID m_itemFieldCreator;
    /* 0018 */ WOWGUID m_itemFieldGiftcreator;
    /* 0020 */ int32_t m_itemFieldStackCount;
    /* 0024 */ uint32_t m_itemFieldDuration;
    /* 0028 */ int32_t m_itemFieldSpellCharges [NUM_ITEM_SPELLS];
    /* 003C */ uint32_t m_itemFieldFlags;
    /* 0040 */ ItemEnchantment m_itemFieldEnchantment [NUM_ENCHANTMENTS];
    /* 00D0 */ uint32_t m_itemFieldPropertySeed;
    /* 00D4 */ int32_t m_itemFieldRandomPropertiesId;
    /* 00D8 */ uint32_t m_itemFieldDurability;
    /* 00DC */ uint32_t m_itemFieldMaxdurability;
    /* 00E0 */ uint32_t m_itemFieldCreatePlayedTime;
    /* 00E4 */ uint32_t m_itemFieldPad;
};

static_assert(sizeof(CGItemData) == (ITEM_END - OBJECT_END) * sizeof(uint32_t), "update field layout");

#endif
