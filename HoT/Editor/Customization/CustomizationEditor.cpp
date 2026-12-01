#include "HoT/Editor/Customization/CustomizationEditor.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
#include "Engine/Source/Model2/M2Data.h"
#include "HoT/DB/Refresh.h"
#include "HoT/Editor/Model/ModelFiles.h"
#include "HoT/Game/Session.h"
#include "HoT/Lua/Script.h"
#include "WoW/Common/ComponentCore/CharacterComponent.h"
#include "WoW/Common/ComponentCore/ComponentUtils.h"
#include "WoW/Source/DB/DBClient/DBClient.h"
#include "WoW/Source/DB/Rec/CharHairGeosetsRec.h"
#include "WoW/Source/DB/Rec/CharSectionsRec.h"
#include "WoW/Source/DB/Rec/CharacterFacialHairStylesRec.h"
#include "WoW/Source/DB/Rec/ChrRacesRec.h"
#include "WoW/Source/DB/Rec/CreatureDisplayInfoExtraRec.h"
#include "WoW/Source/DB/Rec/CreatureDisplayInfoRec.h"
#include "WoW/Source/DB/Rec/CreatureModelDataRec.h"
#include "WoW/Source/Glue/ComponentData.h"
#include "WoW/Source/Object/ObjectClient/Player_C.h"
#include "WoW/Source/Object/ObjectClient/Unit_C.h"
#include "WoW/Source/ObjectMgrClient/ObjectMgrClient.h"
#include "WoW/Source/Ui/ScriptEvents.h"

namespace HoT::Editor::Customization {

static constexpr int8_t kRequiredSecurityLevel = 3;

struct Look {
    int32_t m_skin = -1;
    int32_t m_face = -1;
    int32_t m_hairStyle = -1;
    int32_t m_hairColor = -1;
    int32_t m_facialHair = -1;
    int32_t m_race = -1;
    int32_t m_sex = -1;
    bool m_ignoreBake = false;
    bool m_hideGear = false;

    bool NeedsReload() const {
        return m_race >= 0 || m_hideGear;
    }
};

static std::unordered_map<uint64_t, Look> s_overrides;
static int32_t s_reloadOverrides = 0;
static std::set<std::pair<int32_t, int32_t>> s_dirtyRaces;
static std::set<int32_t> s_dirtyExtras;
static int32_t s_unbakedExtra = 0;
static bool s_lookupDirty = false;

static void SetNumber(lua_State* L, const char* key, double value) {
    lua_pushnumber(L, value);
    lua_setfield(L, -2, key);
}

static void SetBool(lua_State* L, const char* key, bool value) {
    lua_pushboolean(L, value);
    lua_setfield(L, -2, key);
}

static void SetString(lua_State* L, const char* key, const char* value) {
    lua_pushstring(L, value ? value : "");
    lua_setfield(L, -2, key);
}

static int32_t IntField(lua_State* L, int32_t table, const char* key, int32_t fallback) {
    lua_getfield(L, table, key);
    int32_t value = lua_isnumber(L, -1) ? static_cast<int32_t>(lua_tonumber(L, -1)) : fallback;
    lua_pop(L, 1);
    return value;
}

static bool IsPlayer(const CGUnit_C* unit) {
    return (unit->m_obj->m_type & TYPE_PLAYER) != 0;
}

// A unit token, a decimal guid as the selection gives it, or a 0x guid as UnitGUID gives it.
static CGUnit_C* UnitArgument(lua_State* L, int32_t index) {
    if (lua_type(L, index) != LUA_TSTRING) {
        return nullptr;
    }

    const char* text = lua_tostring(L, index);
    WOWGUID guid{ 0 };

    if (text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
        guid.m_guid = std::strtoull(text + 2, nullptr, 16);
    } else if (text[0] >= '0' && text[0] <= '9') {
        guid.m_guid = std::strtoull(text, nullptr, 10);
    } else if (!Script_GetGUIDFromToken(text, guid, false)) {
        return nullptr;
    }

    if (!guid) {
        return nullptr;
    }

    return static_cast<CGUnit_C*>(ClntObjMgrObjectPtr(guid, static_cast<OBJECT_TYPE>(TYPE_UNIT | TYPE_PLAYER), __FILE__, __LINE__));
}

static void Rebuild(CGUnit_C* unit) {
    unit->m_clientFlags |= UNIT_CLIENT_FLAG_COMPONENT_INITIALIZATION_PENDING;
}

static CGUnit_C* UnitByGuid(uint64_t guid) {
    return static_cast<CGUnit_C*>(ClntObjMgrObjectPtr(WOWGUID{ guid }, static_cast<OBJECT_TYPE>(TYPE_UNIT | TYPE_PLAYER), __FILE__, __LINE__));
}

static void CountReloads() {
    s_reloadOverrides = 0;

    for (const auto& pair : s_overrides) {
        s_reloadOverrides += pair.second.NeedsReload() ? 1 : 0;
    }
}

// A new race or dropped gear needs a fresh world model, the attached items and the old body go with the old one.
static void Refresh(CGUnit_C* unit, bool reload) {
    if (reload) {
        unit->UpdateDisplayInfo(1);
    } else {
        Rebuild(unit);
    }
}

static void NativeRaceSex(const CGUnit_C* unit, int32_t& race, int32_t& sex) {
    if (unit->m_displayInfoExtra) {
        race = unit->m_displayInfoExtra->m_displayRaceID;
        sex = unit->m_displayInfoExtra->m_displaySexID;
    } else {
        race = unit->m_unit->m_unitFieldBytes0[0];
        sex = unit->m_unit->m_unitFieldBytes0[2];
    }
}

static int32_t RaceDisplayId(int32_t raceId, int32_t sex) {
    ChrRacesRec* race = g_chrRacesDB.GetRecord(raceId);
    return !race ? 0 : sex == 1 ? race->m_femaleDisplayID : race->m_maleDisplayID;
}

static void PushLook(lua_State* L, const char* key, int32_t skin, int32_t face, int32_t hairStyle, int32_t hairColor, int32_t facialHair) {
    lua_createtable(L, 0, 5);
    SetNumber(L, "skin", skin);
    SetNumber(L, "face", face);
    SetNumber(L, "hairStyle", hairStyle);
    SetNumber(L, "hairColor", hairColor);
    SetNumber(L, "facialHair", facialHair);
    lua_setfield(L, -2, key);
}

static void PushUnit(lua_State* L, CGUnit_C* unit) {
    uint64_t guid = unit->m_obj->m_guid.m_guid;
    CCharacterComponent* component = unit->m_characterComponent;
    CreatureDisplayInfoExtraRec* extra = unit->m_displayInfoExtra;
    bool player = IsPlayer(unit);
    const char* name = unit->GetObjectName();

    lua_createtable(L, 0, 16);
    SetString(L, "guid", std::to_string(guid).c_str());
    SetString(L, "name", name);
    SetBool(L, "isPlayer", player);
    SetBool(L, "hasComponent", component != nullptr);
    SetNumber(L, "extraId", extra ? extra->m_id : 0);
    SetString(L, "bake", extra ? extra->m_bakeName : "");

    int32_t nativeRace = 0;
    int32_t nativeSex = 0;
    NativeRaceSex(unit, nativeRace, nativeSex);
    SetNumber(L, "nativeRace", nativeRace);
    SetNumber(L, "nativeSex", nativeSex);

    if (component) {
        const CharacterPreferences& prefs = component->m_data.m_preferences;
        SetNumber(L, "race", prefs.m_raceID);
        SetNumber(L, "sex", prefs.m_sexID);
        SetNumber(L, "class", prefs.m_classId);
        SetBool(L, "baked", (component->m_data.m_flags & ComponentData::NPC_SKIN) != 0);
        PushLook(L, "current", prefs.m_skinID, prefs.m_faceId, prefs.m_hairStyleId, prefs.m_hairColorId, prefs.m_facialHairId);
    }

    if (player) {
        const CGPlayer_C* asPlayer = static_cast<const CGPlayer_C*>(unit);
        const uint8_t* bytes = asPlayer->m_player->m_playerBytes;
        PushLook(L, "native", bytes[0], bytes[1], bytes[2], bytes[3], asPlayer->m_player->m_playerBytes2[0]);
    } else if (extra) {
        PushLook(L, "native", extra->m_skinID, extra->m_faceID, extra->m_hairStyleID, extra->m_hairColorID, extra->m_facialHairID);
    }

    auto it = s_overrides.find(guid);
    SetBool(L, "overridden", it != s_overrides.end());

    if (it != s_overrides.end()) {
        const Look& look = it->second;
        PushLook(L, "override", look.m_skin, look.m_face, look.m_hairStyle, look.m_hairColor, look.m_facialHair);
        SetBool(L, "ignoreBake", look.m_ignoreBake);
        SetBool(L, "hideGear", look.m_hideGear);
        SetNumber(L, "overrideRace", look.m_race);
        SetNumber(L, "overrideSex", look.m_sex);
    }
}

// CustomizationEditor_GetUnit(unit) -> info or nil, unit is a token or a guid string.
static int32_t Script_GetUnit(lua_State* L) {
    CGUnit_C* unit = UnitArgument(L, 1);

    if (!unit) {
        lua_pushnil(L);
        return 1;
    }

    PushUnit(L, unit);
    return 1;
}

static bool BoolField(lua_State* L, int32_t table, const char* key) {
    lua_getfield(L, table, key);
    bool value = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    return value;
}

// CustomizationEditor_SetUnit(unit, { race, sex, skin, face, hairStyle, hairColor, facialHair, ignoreBake, hideGear }) -> ok, error.
// Client only, missing keys keep the unit's own choice. A race renders that race's model on any unit, sex defaults to the unit's own.
static int32_t Script_SetUnit(lua_State* L) {
    CGUnit_C* unit = UnitArgument(L, 1);

    if (!unit || lua_type(L, 2) != LUA_TTABLE) {
        lua_pushboolean(L, false);
        lua_pushstring(L, "No such unit in view");
        return 2;
    }

    Look look;
    look.m_skin = IntField(L, 2, "skin", -1);
    look.m_face = IntField(L, 2, "face", -1);
    look.m_hairStyle = IntField(L, 2, "hairStyle", -1);
    look.m_hairColor = IntField(L, 2, "hairColor", -1);
    look.m_facialHair = IntField(L, 2, "facialHair", -1);
    look.m_race = IntField(L, 2, "race", -1);
    look.m_sex = IntField(L, 2, "sex", -1);
    look.m_ignoreBake = BoolField(L, 2, "ignoreBake");
    look.m_hideGear = BoolField(L, 2, "hideGear");

    if (look.m_race >= 0) {
        int32_t nativeRace = 0;
        int32_t nativeSex = 0;
        NativeRaceSex(unit, nativeRace, nativeSex);

        if (look.m_sex < 0) {
            look.m_sex = nativeSex;
        }

        if (!g_creatureDisplayInfoDB.GetRecord(RaceDisplayId(look.m_race, look.m_sex))) {
            lua_pushboolean(L, false);
            lua_pushstring(L, "That race has no character model for this sex");
            return 2;
        }
    } else {
        look.m_sex = -1;

        if (!unit->m_characterComponent) {
            lua_pushboolean(L, false);
            lua_pushstring(L, "The unit has no character model, pick a race to give it one");
            return 2;
        }
    }

    uint64_t guid = unit->m_obj->m_guid.m_guid;
    auto it = s_overrides.find(guid);
    bool reload = look.NeedsReload() || (it != s_overrides.end() && it->second.NeedsReload());
    s_overrides[guid] = look;
    CountReloads();
    Refresh(unit, reload);
    lua_pushboolean(L, true);
    return 1;
}

// CustomizationEditor_ClearUnit(unit) -> true when the unit had an override.
static int32_t Script_ClearUnit(lua_State* L) {
    CGUnit_C* unit = UnitArgument(L, 1);
    uint64_t guid = 0;

    if (unit) {
        guid = unit->m_obj->m_guid.m_guid;
    } else if (lua_type(L, 1) == LUA_TSTRING) {
        guid = std::strtoull(lua_tostring(L, 1), nullptr, 10);
    }

    auto it = s_overrides.find(guid);
    bool removed = it != s_overrides.end();
    bool reload = removed && it->second.NeedsReload();

    if (removed) {
        s_overrides.erase(it);
        CountReloads();
    }

    if (removed && unit) {
        Refresh(unit, reload);
    }

    lua_pushboolean(L, removed);
    return 1;
}

// CustomizationEditor_ClearAll() -> how many overrides were dropped.
static int32_t Script_ClearAll(lua_State* L) {
    size_t count = s_overrides.size();
    std::unordered_map<uint64_t, Look> dropped;
    dropped.swap(s_overrides);
    s_reloadOverrides = 0;

    for (const auto& pair : dropped) {
        if (CGUnit_C* unit = UnitByGuid(pair.first)) {
            Refresh(unit, pair.second.NeedsReload());
        }
    }

    lua_pushnumber(L, static_cast<double>(count));
    return 1;
}

// CustomizationEditor_GetOverrides() -> { info, ... } of the overridden units in view, { guid, missing = true } for the rest.
static int32_t Script_GetOverrides(lua_State* L) {
    lua_createtable(L, static_cast<int32_t>(s_overrides.size()), 0);
    int32_t index = 0;

    for (const auto& pair : s_overrides) {
        if (CGUnit_C* unit = UnitByGuid(pair.first)) {
            PushUnit(L, unit);
        } else {
            lua_createtable(L, 0, 2);
            SetString(L, "guid", std::to_string(pair.first).c_str());
            SetBool(L, "missing", true);
        }

        lua_rawseti(L, -2, ++index);
    }

    return 1;
}

// CustomizationEditor_GetSections(race, sex) -> { { id, section, variation, color, flags, textures, active }, ... }, active is false for a row another row with the same slot hides.
static int32_t Script_GetSections(lua_State* L) {
    FlushLookups();
    int32_t race = static_cast<int32_t>(lua_tonumber(L, 1));
    int32_t sex = static_cast<int32_t>(lua_tonumber(L, 2));
    lua_newtable(L);
    int32_t index = 0;

    for (int32_t i = 0; i < g_charSectionsDB.m_numRecords; i++) {
        CharSectionsRec* rec = &g_charSectionsDB.m_records[i];

        if (rec->m_raceID != race || rec->m_sexID != sex) {
            continue;
        }

        CharSectionsRec* active = ComponentGetSectionsRecord(CCharacterComponent::s_chrVarArray, race, sex, static_cast<CHARTEXTUREVARIATIONS>(rec->m_baseSection), rec->m_variationIndex, rec->m_colorIndex, nullptr);

        lua_createtable(L, 0, 7);
        SetNumber(L, "id", rec->m_id);
        SetNumber(L, "section", rec->m_baseSection);
        SetNumber(L, "variation", rec->m_variationIndex);
        SetNumber(L, "color", rec->m_colorIndex);
        SetNumber(L, "flags", rec->m_flags);
        SetBool(L, "active", active == rec);
        lua_createtable(L, CharSectionsRec::COUNT, 0);

        for (int32_t t = 0; t < CharSectionsRec::COUNT; t++) {
            lua_pushstring(L, rec->m_textureName[t] ? rec->m_textureName[t] : "");
            lua_rawseti(L, -2, t + 1);
        }

        lua_setfield(L, -2, "textures");
        lua_rawseti(L, -2, ++index);
    }

    return 1;
}

// CustomizationEditor_GetHairGeosets(race, sex) -> { { id, variation, geoset, showScalp }, ... }.
static int32_t Script_GetHairGeosets(lua_State* L) {
    int32_t race = static_cast<int32_t>(lua_tonumber(L, 1));
    int32_t sex = static_cast<int32_t>(lua_tonumber(L, 2));
    lua_newtable(L);
    int32_t index = 0;

    for (int32_t i = 0; i < g_charHairGeosetsDB.m_numRecords; i++) {
        CharHairGeosetsRec* rec = &g_charHairGeosetsDB.m_records[i];

        if (rec->m_raceID != race || rec->m_sexID != sex) {
            continue;
        }

        lua_createtable(L, 0, 4);
        SetNumber(L, "id", rec->m_id);
        SetNumber(L, "variation", rec->m_variationID);
        SetNumber(L, "geoset", rec->m_geosetID);
        SetBool(L, "showScalp", rec->m_showscalp != 0);
        lua_rawseti(L, -2, ++index);
    }

    return 1;
}

// CustomizationEditor_GetFacialHairStyles(race, sex) -> { { variation, geosets = { beard, moustache, sideburn, jewelry, eyes } }, ... }.
static int32_t Script_GetFacialHairStyles(lua_State* L) {
    int32_t race = static_cast<int32_t>(lua_tonumber(L, 1));
    int32_t sex = static_cast<int32_t>(lua_tonumber(L, 2));
    lua_newtable(L);
    int32_t index = 0;

    for (int32_t i = 0; i < g_characterFacialHairStylesDB.m_numRecords; i++) {
        CharacterFacialHairStylesRec* rec = &g_characterFacialHairStylesDB.m_records[i];

        if (rec->m_raceID != race || rec->m_sexID != sex) {
            continue;
        }

        lua_createtable(L, 0, 2);
        SetNumber(L, "variation", rec->m_variationID);
        lua_createtable(L, CharacterFacialHairStylesRec::COUNT, 0);

        for (int32_t g = 0; g < CharacterFacialHairStylesRec::COUNT; g++) {
            lua_pushnumber(L, rec->m_geoset[g]);
            lua_rawseti(L, -2, g + 1);
        }

        lua_setfield(L, -2, "geosets");
        lua_rawseti(L, -2, ++index);
    }

    return 1;
}

// CustomizationEditor_SetIgnoreBake(extraId) builds NPCs of that character display from their choices instead of the bake, 0 for none.
static int32_t Script_SetIgnoreBake(lua_State* L) {
    int32_t extraId = lua_isnumber(L, 1) ? static_cast<int32_t>(lua_tonumber(L, 1)) : 0;

    if (extraId != s_unbakedExtra) {
        s_dirtyExtras.insert(s_unbakedExtra);
        s_dirtyExtras.insert(extraId);
        s_unbakedExtra = extraId;
    }

    return 0;
}

// Discovery -----------------------------------------------------------------------------------------------------------

static constexpr int32_t kProbeMinimum = 16;
static constexpr int32_t kProbeSlack = 10;
static constexpr int32_t kProbeMaximum = 99;
static constexpr int32_t kDefaultTemplateWeight = 0;

struct SlotTemplates {
    // {v} and {c} in place of the numbers, weighted by how many rows name the texture that way.
    std::vector<std::pair<std::string, int32_t>> m_full;
    // The row's own variation written out and {c}, with every variation that names it that way.
    std::vector<std::pair<std::string, std::set<int32_t>>> m_perVariation;
    int32_t m_rowsWithTexture = 0;
    bool m_defaultPrimary = false;

    void AddFull(const std::string& text, int32_t weight) {
        for (auto& entry : m_full) {
            if (entry.first == text) {
                entry.second += weight;
                return;
            }
        }

        m_full.emplace_back(text, weight);
    }

    void AddPerVariation(const std::string& text, int32_t variation) {
        for (auto& entry : m_perVariation) {
            if (entry.first == text) {
                entry.second.insert(variation);
                return;
            }
        }

        m_perVariation.emplace_back(text, std::set<int32_t>{ variation });
    }
};

static bool IsDigit(char c) {
    return c >= '0' && c <= '9';
}

// Blizzard names end in NN_CC with CC the color. full gets {v} too when NN is the row's variation, hair textures number theirs apart from the style.
static bool TemplateOf(const std::string& path, int32_t variation, int32_t color, std::string& full, std::string& perVariation) {
    size_t slash = path.find_last_of("\\/");
    size_t start = slash == std::string::npos ? 0 : slash + 1;

    if (path.size() < start + 5) {
        return false;
    }

    for (size_t i = path.size() - 5;; i--) {
        bool pair = IsDigit(path[i]) && IsDigit(path[i + 1]) && path[i + 2] == '_' && IsDigit(path[i + 3]) && IsDigit(path[i + 4]);
        bool bounded = (i == start || !IsDigit(path[i - 1])) && (i + 5 == path.size() || !IsDigit(path[i + 5]));

        if (pair && bounded) {
            int32_t a = (path[i] - '0') * 10 + (path[i + 1] - '0');
            int32_t b = (path[i + 3] - '0') * 10 + (path[i + 4] - '0');

            if (b != color) {
                return false;
            }

            std::string head = path.substr(0, i);
            std::string tail = "_{c}" + path.substr(i + 5);
            perVariation = head + path.substr(i, 2) + tail;
            full = a == variation ? head + "{v}" + tail : perVariation;
            return true;
        }

        if (i == start) {
            return false;
        }
    }
}

static bool IsPrimary(const std::string& text) {
    return text.find("{v}") != std::string::npos && text.find("{c}") != std::string::npos;
}

static std::string Expand(std::string text, int32_t variation, int32_t color) {
    char number[8];

    for (const auto& token : { std::make_pair(std::string("{v}"), variation), std::make_pair(std::string("{c}"), color) }) {
        SStrPrintf(number, sizeof(number), "%02d", token.second);

        for (size_t at = text.find(token.first); at != std::string::npos; at = text.find(token.first, at)) {
            text.replace(at, token.first.size(), number);
        }
    }

    return text;
}

static bool TextureFileExists(const std::string& path, std::unordered_map<std::string, bool>& cache) {
    auto it = cache.find(path);

    if (it != cache.end()) {
        return it->second;
    }

    bool exists = Model::Files::GameFileExists(path);

    if (!exists && Model::Files::StripExtension(path) == path) {
        exists = Model::Files::GameFileExists(path + ".blp");
    }

    cache.emplace(path, exists);
    return exists;
}

// Stock naming for a race with no rows to learn from. Skin, face and underwear sit in the sex folder, hair and facial hair in the race folder.
static void AddDefaultTemplates(int32_t section, const char* raceFolder, int32_t sex, SlotTemplates* slots) {
    if (!raceFolder || !*raceFolder) {
        return;
    }

    std::string race = raceFolder;
    std::string gender = sex == 1 ? "Female" : "Male";
    std::string sexBase = "Character\\" + race + "\\" + gender + "\\" + race + gender;
    std::string raceBase = "Character\\" + race + "\\";
    std::string names[CharSectionsRec::COUNT];
    int32_t primary = -1;

    switch (section) {
        case CHARTEXTUREVAR_SKIN:
            names[0] = sexBase + "Skin{v}_{c}.blp";
            names[1] = sexBase + "Skin{v}_{c}_Extra.blp";
            primary = 0;
            break;
        case CHARTEXTUREVAR_FACE:
            names[0] = sexBase + "FaceLower{v}_{c}.blp";
            names[1] = sexBase + "FaceUpper{v}_{c}.blp";
            break;
        case CHARTEXTUREVAR_FACIALHAIR:
            names[0] = raceBase + "FacialLowerHair{v}_{c}.blp";
            names[1] = raceBase + "FacialUpperHair{v}_{c}.blp";
            break;
        case CHARTEXTUREVAR_HAIR:
            names[0] = raceBase + "Hair{v}_{c}.blp";
            names[1] = raceBase + "ScalpLowerHair{v}_{c}.blp";
            names[2] = raceBase + "ScalpUpperHair{v}_{c}.blp";
            break;
        case VARIATION_UNDERWEAR:
            names[0] = sexBase + "NakedPelvisSkin{v}_{c}.blp";
            names[1] = sexBase + "NakedTorsoSkin{v}_{c}.blp";
            break;
        default:
            return;
    }

    for (int32_t slot = 0; slot < CharSectionsRec::COUNT; slot++) {
        if (!names[slot].empty()) {
            slots[slot].AddFull(names[slot], kDefaultTemplateWeight);
            slots[slot].m_defaultPrimary = primary < 0 || primary == slot;
        }
    }
}

static void PushDiscoveredSections(lua_State* L, int32_t race, int32_t sex, const char* raceFolder) {
    lua_newtable(L);
    int32_t index = 0;
    std::unordered_map<std::string, bool> exists;

    for (int32_t section = 0; section < CHARTEXTUREVARIATIONS_NUM; section++) {
        SlotTemplates slots[CharSectionsRec::COUNT];
        std::set<std::pair<int32_t, int32_t>> taken;
        int32_t rows = 0;
        int32_t maxVariation = 0;
        int32_t maxColor = 0;

        for (int32_t i = 0; i < g_charSectionsDB.m_numRecords; i++) {
            CharSectionsRec* rec = &g_charSectionsDB.m_records[i];

            if (rec->m_raceID != race || rec->m_sexID != sex || rec->m_baseSection != section) {
                continue;
            }

            rows++;
            taken.insert({ rec->m_variationIndex, rec->m_colorIndex });
            maxVariation = std::max(maxVariation, rec->m_variationIndex);
            maxColor = std::max(maxColor, rec->m_colorIndex);

            for (int32_t slot = 0; slot < CharSectionsRec::COUNT; slot++) {
                const char* texture = rec->m_textureName[slot];
                std::string full;
                std::string perVariation;

                if (texture && *texture) {
                    slots[slot].m_rowsWithTexture++;

                    if (TemplateOf(texture, rec->m_variationIndex, rec->m_colorIndex, full, perVariation)) {
                        slots[slot].AddFull(full, 1);
                        slots[slot].AddPerVariation(perVariation, rec->m_variationIndex);
                    }
                }
            }
        }

        if (rows == 0) {
            AddDefaultTemplates(section, raceFolder, sex, slots);
        }

        // New variations only come from a slot where nearly every row names its texture by variation and color, faces for one.
        std::vector<std::string> primaries;

        for (SlotTemplates& slot : slots) {
            std::sort(slot.m_full.begin(), slot.m_full.end(), [](const auto& a, const auto& b) { return a.second > b.second; });

            for (const auto& entry : slot.m_full) {
                bool learned = rows > 0 && slot.m_rowsWithTexture > 0 && entry.second * 10 >= slot.m_rowsWithTexture * 9;
                bool fallback = rows == 0 && slot.m_defaultPrimary;

                if (IsPrimary(entry.first) && (learned || fallback)) {
                    primaries.push_back(entry.first);
                }
            }
        }

        bool fixedVariation = section == CHARTEXTUREVAR_SKIN || section == VARIATION_UNDERWEAR;
        int32_t variations = fixedVariation ? 0 : std::min(std::max(maxVariation + kProbeSlack, kProbeMinimum), kProbeMaximum);
        int32_t colors = std::min(std::max(maxColor + kProbeSlack, kProbeMinimum), kProbeMaximum);
        std::set<std::pair<int32_t, int32_t>> found;

        auto probe = [&](const std::string& pattern, int32_t v, int32_t c) {
            if (!taken.count({ v, c }) && !found.count({ v, c }) && TextureFileExists(Expand(pattern, v, c), exists)) {
                found.insert({ v, c });
            }
        };

        for (const std::string& pattern : primaries) {
            for (int32_t v = 0; v <= variations; v++) {
                for (int32_t c = 0; c <= colors; c++) {
                    probe(pattern, v, c);
                }
            }
        }

        // New colors of the variations that exist, through each variation's own texture names.
        for (SlotTemplates& slot : slots) {
            for (const auto& entry : slot.m_perVariation) {
                for (int32_t v : entry.second) {
                    for (int32_t c = 0; c <= colors; c++) {
                        probe(entry.first, v, c);
                    }
                }
            }
        }

        for (const auto& slotKey : found) {
            lua_createtable(L, 0, 6);
            SetNumber(L, "section", section);
            SetNumber(L, "variation", slotKey.first);
            SetNumber(L, "color", slotKey.second);
            SetBool(L, "guessed", rows == 0);
            lua_createtable(L, CharSectionsRec::COUNT, 0);
            int32_t filled = 0;

            for (int32_t slot = 0; slot < CharSectionsRec::COUNT; slot++) {
                std::vector<std::string> tries;

                for (const auto& entry : slots[slot].m_perVariation) {
                    if (entry.second.count(slotKey.first)) {
                        tries.push_back(entry.first);
                    }
                }

                for (const auto& entry : slots[slot].m_full) {
                    tries.push_back(entry.first);
                }

                std::string texture;

                for (const std::string& pattern : tries) {
                    std::string candidate = Expand(pattern, slotKey.first, slotKey.second);

                    if (TextureFileExists(candidate, exists)) {
                        texture = candidate;
                        filled++;
                        break;
                    }
                }

                lua_pushstring(L, texture.c_str());
                lua_rawseti(L, -2, slot + 1);
            }

            lua_setfield(L, -2, "textures");
            SetNumber(L, "found", filled);
            lua_rawseti(L, -2, ++index);
        }
    }
}

static bool ReadSkinGeosets(const std::string& modelPath, std::set<int32_t>& geosets) {
    static constexpr uint32_t kSkinMagic = 'NIKS';
    static constexpr size_t kSectionsArray = 0x1C;
    std::vector<uint8_t> data;

    if (!Model::Files::ReadGameFile(Model::Files::StripExtension(modelPath) + "00.skin", data) || data.size() < kSectionsArray + 8) {
        return false;
    }

    uint32_t magic;
    uint32_t count;
    uint32_t offset;
    std::memcpy(&magic, data.data(), 4);
    std::memcpy(&count, data.data() + kSectionsArray, 4);
    std::memcpy(&offset, data.data() + kSectionsArray + 4, 4);

    if (magic != kSkinMagic || offset > data.size() || count > (data.size() - offset) / sizeof(M2SkinSectionFile)) {
        return false;
    }

    for (uint32_t i = 0; i < count; i++) {
        uint16_t id;
        std::memcpy(&id, data.data() + offset + i * sizeof(M2SkinSectionFile), 2);
        geosets.insert(id);
    }

    return true;
}

// Facial hair style slots in CharacterFacialHairStylesRec order, as geoset groups.
static const int32_t kFacialGroups[CharacterFacialHairStylesRec::COUNT] = { CHARGEOSET_BEARD, CHARGEOSET_MOUSTACHE, CHARGEOSET_SIDEBURN, CHARGEOSET_FACIALJEWELRY, CHARGEOSET_EYEEFFECTS };

static void PushDiscoveredGeosets(lua_State* L, int32_t race, int32_t sex, const std::set<int32_t>& geosets) {
    std::set<int32_t> usedHair;

    for (int32_t i = 0; i < g_charHairGeosetsDB.m_numRecords; i++) {
        CharHairGeosetsRec* rec = &g_charHairGeosetsDB.m_records[i];

        if (rec->m_raceID == race && rec->m_sexID == sex) {
            usedHair.insert(rec->m_geosetID > 0 ? rec->m_geosetID : 1);
        }
    }

    lua_newtable(L);
    int32_t index = 0;

    for (int32_t id : geosets) {
        if (id >= 1 && id <= LAST_VARIANT && !usedHair.count(id)) {
            lua_createtable(L, 0, 1);
            SetNumber(L, "geoset", id);
            lua_rawseti(L, -2, ++index);
        }
    }

    lua_setfield(L, -2, "hair");

    std::set<int32_t> usedFacial[CharacterFacialHairStylesRec::COUNT];

    for (int32_t i = 0; i < g_characterFacialHairStylesDB.m_numRecords; i++) {
        CharacterFacialHairStylesRec* rec = &g_characterFacialHairStylesDB.m_records[i];

        if (rec->m_raceID == race && rec->m_sexID == sex) {
            for (int32_t slot = 0; slot < CharacterFacialHairStylesRec::COUNT; slot++) {
                usedFacial[slot].insert(rec->m_geoset[slot]);
            }
        }
    }

    lua_newtable(L);
    index = 0;

    for (int32_t slot = 0; slot < CharacterFacialHairStylesRec::COUNT; slot++) {
        int32_t base = kFacialGroups[slot] * GROUP_SIZE;

        for (int32_t id : geosets) {
            int32_t value = id - base;

            if (value >= 1 && value <= LAST_VARIANT && !usedFacial[slot].count(value)) {
                lua_createtable(L, 0, 3);
                SetNumber(L, "slot", slot + 1);
                SetNumber(L, "value", value);
                SetNumber(L, "geoset", id);
                lua_rawseti(L, -2, ++index);
            }
        }
    }

    lua_setfield(L, -2, "facial");
}

// CustomizationEditor_Discover(race, sex) -> { model, skinRead, sections = { { section, variation, color, textures, found, guessed } }, hair = { { geoset } }, facial = { { slot, value, geoset } } }.
// Texture sets on disk with no CharSections row, and stock model geosets no hair or facial hair style uses.
static int32_t Script_Discover(lua_State* L) {
    FlushLookups();
    int32_t race = static_cast<int32_t>(lua_tonumber(L, 1));
    int32_t sex = static_cast<int32_t>(lua_tonumber(L, 2));
    ChrRacesRec* raceRec = g_chrRacesDB.GetRecord(race);
    CreatureDisplayInfoRec* display = g_creatureDisplayInfoDB.GetRecord(RaceDisplayId(race, sex));
    CreatureModelDataRec* model = display ? g_creatureModelDataDB.GetRecord(display->m_modelID) : nullptr;
    std::string modelPath = model && model->m_modelName ? model->m_modelName : "";
    std::set<int32_t> geosets;
    bool skinRead = !modelPath.empty() && ReadSkinGeosets(modelPath, geosets);

    lua_createtable(L, 0, 5);
    SetString(L, "model", modelPath.c_str());
    SetBool(L, "skinRead", skinRead);
    PushDiscoveredSections(L, race, sex, raceRec ? raceRec->m_clientFileString : nullptr);
    lua_setfield(L, -2, "sections");
    PushDiscoveredGeosets(L, race, sex, geosets);
    return 1;
}

template <lua_CFunction Function>
static int32_t Gated(lua_State* L) {
    if (!Session::HasClearance(kRequiredSecurityLevel)) {
        return 0;
    }

    return Function(L);
}

void Apply() {
    Lua::RegisterFunction("CustomizationEditor_GetUnit", Gated<Script_GetUnit>);
    Lua::RegisterFunction("CustomizationEditor_SetUnit", Gated<Script_SetUnit>);
    Lua::RegisterFunction("CustomizationEditor_ClearUnit", Gated<Script_ClearUnit>);
    Lua::RegisterFunction("CustomizationEditor_ClearAll", Gated<Script_ClearAll>);
    Lua::RegisterFunction("CustomizationEditor_GetOverrides", Gated<Script_GetOverrides>);
    Lua::RegisterFunction("CustomizationEditor_GetSections", Gated<Script_GetSections>);
    Lua::RegisterFunction("CustomizationEditor_GetHairGeosets", Gated<Script_GetHairGeosets>);
    Lua::RegisterFunction("CustomizationEditor_GetFacialHairStyles", Gated<Script_GetFacialHairStyles>);
    Lua::RegisterFunction("CustomizationEditor_SetIgnoreBake", Gated<Script_SetIgnoreBake>);
    Lua::RegisterFunction("CustomizationEditor_Discover", Gated<Script_Discover>);
}

static int32_t RebuildDirtyCallback(WOWGUID guid, void* param) {
    auto* unit = static_cast<CGUnit_C*>(ClntObjMgrObjectPtr(guid, static_cast<OBJECT_TYPE>(TYPE_UNIT | TYPE_PLAYER), __FILE__, __LINE__));

    if (unit && unit->m_displayInfoExtra && s_dirtyExtras.count(unit->m_displayInfoExtra->m_id)) {
        Rebuild(unit);
    } else if (unit && unit->m_characterComponent) {
        const CharacterPreferences& prefs = unit->m_characterComponent->m_data.m_preferences;

        if (s_dirtyRaces.count({ static_cast<int32_t>(prefs.m_raceID), static_cast<int32_t>(prefs.m_sexID) })) {
            Rebuild(unit);
        }
    }

    return 1;
}

void FlushLookups() {
    if (s_lookupDirty) {
        s_lookupDirty = false;
        HoT::DB::RebuildCharacterComponentLookups();
    }
}

void OnIdle() {
    FlushLookups();

    if (!s_dirtyRaces.empty() || !s_dirtyExtras.empty()) {
        if (ClntObjMgrGetActivePlayerObj()) {
            ClntObjMgrEnumVisibleObjects(RebuildDirtyCallback, nullptr);
        }

        s_dirtyRaces.clear();
        s_dirtyExtras.clear();
    }
}

void OnGameDestroy() {
    s_overrides.clear();
    s_reloadOverrides = 0;
    s_dirtyRaces.clear();
    s_dirtyExtras.clear();
    s_unbakedExtra = 0;
}

void OnRowWritten(const char* stem, int32_t id, bool inserted) {
    if (!strcmp(stem, "CreatureDisplayInfoExtra")) {
        s_dirtyExtras.insert(id);
        return;
    }

    if (!strcmp(stem, "CharHairGeosets")) {
        if (CharHairGeosetsRec* rec = g_charHairGeosetsDB.GetRecord(id)) {
            s_dirtyRaces.insert({ rec->m_raceID, rec->m_sexID });
        }

        return;
    }

    CharSectionsRec* rec = g_charSectionsDB.GetRecord(id);

    if (!rec) {
        return;
    }

    s_dirtyRaces.insert({ rec->m_raceID, rec->m_sexID });

    // Texture and flag edits land in the record the lookup already points at, only a new row or a moved slot needs a rebuild.
    if (inserted || (rec->m_baseSection >= 0 && rec->m_baseSection < CHARTEXTUREVARIATIONS_NUM
        && ComponentGetSectionsRecord(CCharacterComponent::s_chrVarArray, rec->m_raceID, rec->m_sexID, static_cast<CHARTEXTUREVARIATIONS>(rec->m_baseSection), rec->m_variationIndex, rec->m_colorIndex, nullptr) != rec)) {
        s_lookupDirty = true;
    }
}

bool ApplyOverride(const CGUnit_C* unit, ComponentData* data) {
    if (!unit || !data) {
        return false;
    }

    if (s_unbakedExtra && unit->m_displayInfoExtra && unit->m_displayInfoExtra->m_id == s_unbakedExtra) {
        data->m_flags &= ~ComponentData::NPC_SKIN;
        data->m_npcSkinTexture[0] = '\0';
    }

    if (s_overrides.empty()) {
        return false;
    }

    auto it = s_overrides.find(unit->m_obj->m_guid.m_guid);

    if (it == s_overrides.end()) {
        return false;
    }

    const Look& look = it->second;
    CharacterPreferences& prefs = data->m_preferences;

    if (look.m_race >= 0) {
        prefs.m_raceID = static_cast<uint32_t>(look.m_race);
        prefs.m_sexID = static_cast<uint32_t>(look.m_sex);
    }

    if (look.m_skin >= 0) {
        prefs.m_skinID = static_cast<uint32_t>(look.m_skin);
    }

    if (look.m_face >= 0) {
        prefs.m_faceId = static_cast<uint32_t>(look.m_face);
    }

    if (look.m_hairStyle >= 0) {
        prefs.m_hairStyleId = static_cast<uint32_t>(look.m_hairStyle);
    }

    if (look.m_hairColor >= 0) {
        prefs.m_hairColorId = static_cast<uint32_t>(look.m_hairColor);
    }

    if (look.m_facialHair >= 0) {
        prefs.m_facialHairId = static_cast<uint32_t>(look.m_facialHair);
    }

    // The bake is drawn for the unit's own race and has its armor painted on.
    if (look.m_ignoreBake || look.m_hideGear || look.m_race >= 0) {
        data->m_flags &= ~ComponentData::NPC_SKIN;
        data->m_npcSkinTexture[0] = '\0';
    }

    return true;
}

CreatureDisplayInfoRec* DisplayOverride(const CGUnit_C* unit) {
    if (!s_reloadOverrides || !unit) {
        return nullptr;
    }

    auto it = s_overrides.find(unit->m_obj->m_guid.m_guid);

    if (it == s_overrides.end() || it->second.m_race < 0) {
        return nullptr;
    }

    int32_t displayId = RaceDisplayId(it->second.m_race, it->second.m_sex);
    return displayId ? g_creatureDisplayInfoDB.GetRecord(displayId) : nullptr;
}

bool HidesGear(const CM2Model* model) {
    if (!s_reloadOverrides || !model) {
        return false;
    }

    for (const auto& pair : s_overrides) {
        if (!pair.second.m_hideGear) {
            continue;
        }

        CGUnit_C* unit = UnitByGuid(pair.first);

        if (unit && unit->m_worldModel == model) {
            return true;
        }
    }

    return false;
}

}
