#include <cstddef>
#include <cstdint>
#include "WoW/Common/ComponentCore/ComponentUtils.h"
#include "Engine/Source/Storm/H/storm.h"
#include "WoW/Source/DB/DBClient/DBClient.h"
#include "WoW/Source/DB/Rec/CharSectionsRec.h"
#include "WoW/Source/DB/Rec/CharacterFacialHairStylesRec.h"
#include "WoW/Common/Types.h"
static constexpr int32_t UNITSEX_NUM_SEXES = 2;
#include "WoW/Common/ComponentCore/CharacterComponent.h"

// VERIFY: 764bd294 manual
// OFFSET: 0x004F39A0
bool ComponentFlagsMatch(uint32_t flags, COMPONENT_SELECTION selection) {
    switch (selection) {
        case COMPONENT_SELECTION_0:
            return (flags & CharSectionsRec::PLAYER) && !(flags & CharSectionsRec::DEATH_KNIGHT_OR_NPC_SKIN);

        case COMPONENT_SELECTION_1:
            return (flags & CharSectionsRec::PLAYER) && (flags & CharSectionsRec::DEATH_KNIGHT_VARIANTS) && !(flags & CharSectionsRec::NPC_SKIN);

        case COMPONENT_SELECTION_2:
            return (flags & CharSectionsRec::PLAYER_OR_BARBERSHOP) && !(flags & CharSectionsRec::DEATH_KNIGHT_OR_NPC_SKIN);

        case COMPONENT_SELECTION_3:
            return (flags & CharSectionsRec::PLAYER_OR_BARBERSHOP) && (flags & CharSectionsRec::DEATH_KNIGHT_VARIANTS) && !(flags & CharSectionsRec::NPC_SKIN);

        case COMPONENT_SELECTION_4:
            return true;

        case COMPONENT_SELECTION_5:
            return !(flags & CharSectionsRec::DEATH_KNIGHT_OR_NPC_SKIN);

        case COMPONENT_SELECTION_6:
            return (flags & CharSectionsRec::DEATH_KNIGHT_VARIANTS) && !(flags & CharSectionsRec::NPC_SKIN);

        default:
            return false;
    }
}

// VERIFY: e1c0c168 manual
// OFFSET: 0x004F3A40
COMPONENT_SELECTION GetSelectionFromContext(COMPONENT_CONTEXT context, int32_t classID) {
    switch (context) {
        case COMPONENT_CONTEXT_1:
            return static_cast<COMPONENT_SELECTION>((classID == CLASS_DEATH_KNIGHT) + COMPONENT_SELECTION_2);

        case COMPONENT_CONTEXT_2:
            return COMPONENT_SELECTION_4;

        case COMPONENT_CONTEXT_3:
            return static_cast<COMPONENT_SELECTION>((classID == CLASS_DEATH_KNIGHT) + COMPONENT_SELECTION_5);

        default:
            return static_cast<COMPONENT_SELECTION>(classID == CLASS_DEATH_KNIGHT);
    }
}

// VERIFY: 8a1f047c manual
// OFFSET: 0x004F3A90
COMPONENT_CONTEXT GetContextFromSelection(COMPONENT_SELECTION selection) {
    switch (selection) {
        case COMPONENT_SELECTION_2:
        case COMPONENT_SELECTION_3:
            return COMPONENT_CONTEXT_1;

        case COMPONENT_SELECTION_4:
            return COMPONENT_CONTEXT_2;

        case COMPONENT_SELECTION_5:
        case COMPONENT_SELECTION_6:
            return COMPONENT_CONTEXT_3;

        default:
            return COMPONENT_CONTEXT_0;
    }
}

static bool ComponentIsValidRaceSex(int32_t raceID, int32_t sexID) {
    return raceID >= 0 && sexID >= 0 && sexID < 2 && static_cast<uint32_t>(raceID * 2 + sexID) < CCharacterComponent::s_chrVarArrayLength;
}

// VERIFY: 28ddfb49 manual
// OFFSET: 0x004F3AE0
int32_t ComponentGetNumVariations(st_race* lookup, int32_t raceID, int32_t sexID, CHARTEXTUREVARIATIONS variation) {
    if (!ComponentIsValidRaceSex(raceID, sexID)) {
        return 0;
    }

    CharVariationList& list = lookup[raceID * 2 + sexID].m_variation[variation];

    if (!list.m_variation) {
        return 0;
    }

    return list.m_numVariations;
}

// VERIFY: 725a4a25 auto
// OFFSET: 0x004F3B10
int32_t ComponentGetNumColors(st_race* lookup, int32_t raceID, int32_t sexID, CHARTEXTUREVARIATIONS variation, int32_t variationIndex) {
    if (!ComponentIsValidRaceSex(raceID, sexID)) {
        return 0;
    }

    CharVariationList& list = lookup[raceID * 2 + sexID].m_variation[variation];

    if (!list.m_variation || variationIndex >= list.m_numVariations || list.m_numVariations <= 0 || !list.m_variation[variationIndex].m_color) {
        return 0;
    }

    return list.m_variation[variationIndex].m_numColors;
}

// VERIFY: 387cd93c manual
// OFFSET: 0x004F3B50
bool ComponentValidateBase(st_race* lookup, int32_t raceID, int32_t sexID, CHARTEXTUREVARIATIONS variation, int32_t variationIndex, int32_t colorIndex) {
    if (!ComponentIsValidRaceSex(raceID, sexID)) {
        return false;
    }

    if (static_cast<uint32_t>(variation) >= CHARTEXTUREVARIATIONS_NUM || variationIndex < 0) {
        return false;
    }

    CharVariationList& list = lookup[raceID * 2 + sexID].m_variation[variation];

    if (variationIndex >= list.m_numVariations || !list.m_numVariations || colorIndex < 0) {
        return false;
    }

    int32_t numColors = list.m_variation[variationIndex].m_numColors;

    return colorIndex < numColors && numColors;
}

// VERIFY: 04a6cba3 manual
// OFFSET: 0x004F3BA0
CharSectionsRec* ComponentGetSectionsRecord(st_race* lookup, int32_t raceID, int32_t sexID, CHARTEXTUREVARIATIONS variation, int32_t variationIndex, int32_t colorIndex, bool* found) {
    if (ComponentIsValidRaceSex(raceID, sexID) && static_cast<uint32_t>(variation) < CHARTEXTUREVARIATIONS_NUM && variationIndex >= 0) {
        CharVariationList& list = lookup[raceID * 2 + sexID].m_variation[variation];

        if (variationIndex < list.m_numVariations && list.m_numVariations && colorIndex >= 0) {
            int32_t numColors = list.m_variation[variationIndex].m_numColors;

            if (colorIndex < numColors && numColors) {
                if (found) {
                    *found = true;
                }

                return list.m_variation[variationIndex].m_color[colorIndex];
            }
        }
    }

    if (found) {
        *found = false;
    }

    return nullptr;
}

// VERIFY: e6e73c05 manual
// OFFSET: 0x004F3C10
bool ComponentValidateSkin(st_race* lookup, int32_t raceID, int32_t sexID, int32_t classID, int32_t colorIndex, COMPONENT_CONTEXT context) {
    if (!ComponentIsValidRaceSex(raceID, sexID)) {
        return false;
    }

    CharVariationList& list = lookup[raceID * 2 + sexID].m_variation[CHARTEXTUREVAR_SKIN];

    if (list.m_numVariations <= 0 || colorIndex < 0) {
        return false;
    }

    CharColorList& colors = list.m_variation[0];

    if (colorIndex >= colors.m_numColors || !colors.m_numColors || !colors.m_color[colorIndex]) {
        return false;
    }

    return ComponentFlagsMatch(colors.m_color[colorIndex]->m_flags, GetSelectionFromContext(context, classID));
}

// VERIFY: 4e4d2364 manual
// OFFSET: 0x004F3C70
bool ComponentValidateHair(st_race* lookup, int32_t raceID, int32_t sexID, int32_t classID, int32_t colorIndex, int32_t variationIndex, COMPONENT_CONTEXT context) {
    if (!ComponentIsValidRaceSex(raceID, sexID)) {
        return false;
    }

    if (variationIndex < 0) {
        return false;
    }

    CharVariationList& list = lookup[raceID * 2 + sexID].m_variation[CHARTEXTUREVAR_HAIR];

    if (variationIndex >= list.m_numVariations || !list.m_numVariations || colorIndex < 0) {
        return false;
    }

    CharColorList& colors = list.m_variation[variationIndex];

    if (colorIndex >= colors.m_numColors || !colors.m_numColors || !colors.m_color[colorIndex]) {
        return false;
    }

    return ComponentFlagsMatch(colors.m_color[colorIndex]->m_flags, GetSelectionFromContext(context, classID));
}

// VERIFY: e3e5bf4a manual
// OFFSET: 0x004F3CE0
bool ComponentValidateFace(st_race* lookup, int32_t raceID, int32_t sexID, int32_t classID, int32_t colorIndex, int32_t variationIndex, COMPONENT_CONTEXT context) {
    if (!ComponentIsValidRaceSex(raceID, sexID)) {
        return false;
    }

    if (variationIndex < 0) {
        return false;
    }

    CharVariationList& list = lookup[raceID * 2 + sexID].m_variation[CHARTEXTUREVAR_FACE];

    if (variationIndex >= list.m_numVariations || !list.m_numVariations || colorIndex < 0) {
        return false;
    }

    CharColorList& colors = list.m_variation[variationIndex];

    if (colorIndex >= colors.m_numColors || !colors.m_numColors || !colors.m_color[colorIndex]) {
        return false;
    }

    return ComponentFlagsMatch(colors.m_color[colorIndex]->m_flags, GetSelectionFromContext(context, classID));
}

// VERIFY: 9668fbd0 auto
// OFFSET: 0x004F3D50
bool ComponentValidateFacialFeature(st_race* lookup, uint32_t* facialFeatures, int32_t raceID, int32_t sexID, int32_t classID, int32_t colorIndex, int32_t variationIndex, COMPONENT_CONTEXT context) {
    if (!ComponentIsValidRaceSex(raceID, sexID)) {
        return false;
    }

    if (variationIndex < 0) {
        return false;
    }

    int32_t index = raceID * 2 + sexID;

    if (static_cast<uint32_t>(variationIndex) > facialFeatures[index]) {
        return false;
    }

    CharVariationList& list = lookup[index].m_variation[CHARTEXTUREVAR_FACIALHAIR];

    if (variationIndex >= list.m_numVariations || !list.m_numVariations || colorIndex < 0) {
        return true;
    }

    CharColorList& colors = list.m_variation[variationIndex];

    if (colorIndex >= colors.m_numColors || !colors.m_numColors) {
        return true;
    }

    if (!colors.m_color[colorIndex]) {
        return false;
    }

    return ComponentFlagsMatch(colors.m_color[colorIndex]->m_flags, GetSelectionFromContext(context, classID));
}

// VERIFY: 432f1f55 manual
// OFFSET: 0x004F3DD0
int32_t BuildComponentArray(uint32_t count, st_race** lookupOut) {
    if (!lookupOut) {
        return 0;
    }

    st_race* lookup = new (__FILE__, __LINE__) st_race[count];

    // Rows can come in any order, the editor appends new ones at the end of the table.
    auto listOf = [lookup, count](const CharSectionsRec* rec) -> CharVariationList* {
        if (rec->m_baseSection < 0 || rec->m_baseSection >= CHARTEXTUREVARIATIONS_NUM || rec->m_raceID < 0 || rec->m_sexID < 0 || rec->m_sexID >= UNITSEX_NUM_SEXES || rec->m_variationIndex < 0 || rec->m_colorIndex < 0) {
            return nullptr;
        }

        uint32_t index = static_cast<uint32_t>(rec->m_raceID) * UNITSEX_NUM_SEXES + static_cast<uint32_t>(rec->m_sexID);
        return index < count ? &lookup[index].m_variation[rec->m_baseSection] : nullptr;
    };

    for (int32_t i = 0; i < g_charSectionsDB.m_numRecords; i++) {
        CharSectionsRec* rec = &g_charSectionsDB.m_records[i];

        if (CharVariationList* list = listOf(rec)) {
            if (list->m_numVariations <= rec->m_variationIndex) {
                list->m_numVariations = rec->m_variationIndex + 1;
            }
        }
    }

    for (uint32_t i = 0; i < count; i++) {
        for (CharVariationList& list : lookup[i].m_variation) {
            if (list.m_numVariations > 0) {
                list.m_variation = new (__FILE__, __LINE__) CharColorList[list.m_numVariations];
            }
        }
    }

    for (int32_t i = 0; i < g_charSectionsDB.m_numRecords; i++) {
        CharSectionsRec* rec = &g_charSectionsDB.m_records[i];

        if (CharVariationList* list = listOf(rec)) {
            CharColorList& colors = list->m_variation[rec->m_variationIndex];

            if (colors.m_numColors <= rec->m_colorIndex) {
                colors.m_numColors = rec->m_colorIndex + 1;
            }
        }
    }

    for (uint32_t i = 0; i < count; i++) {
        for (CharVariationList& list : lookup[i].m_variation) {
            for (int32_t v = 0; v < list.m_numVariations; v++) {
                CharColorList& colors = list.m_variation[v];

                if (colors.m_numColors > 0) {
                    colors.m_color = new (__FILE__, __LINE__) CharSectionsRec*[colors.m_numColors]();
                }
            }
        }
    }

    for (int32_t i = 0; i < g_charSectionsDB.m_numRecords; i++) {
        CharSectionsRec* rec = &g_charSectionsDB.m_records[i];

        if (CharVariationList* list = listOf(rec)) {
            list->m_variation[rec->m_variationIndex].m_color[rec->m_colorIndex] = rec;
        }
    }

    *lookupOut = lookup;

    return 1;
}

// VERIFY: 4f2a06af manual
// OFFSET: 0x004F41B0
int32_t CountFacialFeatures(uint32_t count, uint32_t** facialFeatures) {
    uint32_t* counts = static_cast<uint32_t*>(SMemAlloc(sizeof(uint32_t) * count, __FILE__, __LINE__, SMEM_FLAG_ZEROMEMORY));

    if (!counts) {
        return 0;
    }

    for (int32_t i = 0; i < g_characterFacialHairStylesDB.m_numRecords; i++) {
        CharacterFacialHairStylesRec* rec = (i < 0 || i >= g_characterFacialHairStylesDB.m_numRecords) ? nullptr : &g_characterFacialHairStylesDB.m_records[i];

        if (!rec) {
            return 0;
        }

        counts[rec->m_raceID * 2 + rec->m_sexID]++;
    }

    *facialFeatures = counts;

    return 1;
}
