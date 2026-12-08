#ifndef WOW_SOURCE_OBJECT_CORPSE_H
#define WOW_SOURCE_OBJECT_CORPSE_H

#include <cstddef>
#include <cstdint>
#include "WoW/Source/Object/WGUID.h"
#include "WoW/Source/Object/Object.h"

class CGCorpseData;

enum CORPSE_FIELD_FLAG : uint32_t {
    CORPSE_FIELD_FLAG_NONE               = 0x00000000u,
    CORPSE_FIELD_FLAG_BONES              = 0x00000001u,
    CORPSE_FIELD_FLAG_PVP                = 0x00000004u,
    CORPSE_FIELD_FLAG_HIDE_HELM          = 0x00000008u,
    CORPSE_FIELD_FLAG_HIDE_CLOAK         = 0x00000010u,
    CORPSE_FIELD_FLAG_SKINNABLE          = 0x00000020u,
};

enum CORPSE_DYNAMIC_FLAGS : uint32_t {
    CORPSE_DFLAG_LOOTABLE = 0x1,
};

class CGCorpse {
    public:
    static const uint32_t s_mirrorFields[3];

    static uint32_t DescriptorToMirrorOffset(uint32_t offset, uint32_t size, int32_t local, uint32_t base);
    static uint32_t GetSavedIndexFromDataIndex(uint32_t index, uint32_t count, int32_t local);
    static int32_t TotalFieldsSaved();

    /* 0000 */ CGCorpseData* m_corpse;
    /* 0004 */ void* m_corpseMirror;
};

class CGCorpseData {
    public:
    /* 0000 */ WOWGUID m_corpseFieldOwner;
    /* 0008 */ WOWGUID m_corpseFieldParty;
    /* 0010 */ uint32_t m_corpseFieldDisplayId;
    /* 0014 */ uint32_t m_corpseFieldItem [19];
    /* 0060 */ uint8_t m_corpseFieldBytes1 [4];
    /* 0064 */ uint8_t m_corpseFieldBytes2 [4];
    /* 0068 */ uint32_t m_corpseFieldGuild;
    /* 006C */ uint32_t m_corpseFieldFlags;
    /* 0070 */ uint32_t m_corpseFieldDynamicFlags;
    /* 0074 */ uint32_t m_corpseFieldPad;
};

static_assert(sizeof(CGCorpseData) == (CORPSE_END - OBJECT_END) * sizeof(uint32_t), "update field layout");

#endif
