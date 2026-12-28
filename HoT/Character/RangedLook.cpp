#include "HoT/Character/RangedLook.h"
#include "WoW/Common/ComponentCore/Types.h"
#include "WoW/Source/DB/DBClient/DBClient.h"
#include "WoW/Source/DB/Rec/ItemDisplayInfoRec.h"
#include "WoW/Source/Object/ItemStats.h"

namespace HoT::RangedLook {

static bool s_useItemType = false;

ItemTypeScope::ItemTypeScope() : m_previous(s_useItemType) {
    s_useItemType = true;
}

ItemTypeScope::~ItemTypeScope() {
    s_useItemType = this->m_previous;
}

void Apply(uint32_t displayId, uint32_t& subclass, uint32_t& inventoryType) {
    if (s_useItemType || (inventoryType != INVTYPE_RANGED && inventoryType != INVTYPE_THROWN && inventoryType != INVTYPE_RANGEDRIGHT)) {
        return;
    }

    ItemDisplayInfoRec rec;

    if (!g_itemDisplayInfoDB.GetRecord(displayId, &rec)) {
        return;
    }

    // The spell visual of a ranged display names its weapon type.
    switch (rec.m_spellVisualID) {
        case 5:
        case 10197:
            subclass = ITEM_SUBCLASS_WEAPON_BOW;
            inventoryType = INVTYPE_RANGED;
            break;

        case 224:
            subclass = ITEM_SUBCLASS_WEAPON_GUN;
            inventoryType = INVTYPE_RANGEDRIGHT;
            break;

        case 743:
        case 16896:
            subclass = ITEM_SUBCLASS_WEAPON_CROSSBOW;
            inventoryType = INVTYPE_RANGEDRIGHT;
            break;

        case 225:
        case 226:
        case 228:
        case 229:
        case 2797:
        case 2798:
        case 2799:
            subclass = ITEM_SUBCLASS_WEAPON_WAND;
            inventoryType = INVTYPE_RANGEDRIGHT;
            break;

        case 98:
        case 2026:
        case 2027:
        case 3739:
        case 4081:
            subclass = ITEM_SUBCLASS_WEAPON_THROWN;
            inventoryType = INVTYPE_THROWN;
            break;

        default:
            break;
    }
}

}
