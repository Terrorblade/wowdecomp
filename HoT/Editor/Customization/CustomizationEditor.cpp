#include "HoT/Editor/Customization/CustomizationEditor.h"
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include "HoT/DB/Refresh.h"
#include "HoT/Game/Session.h"
#include "HoT/Lua/Script.h"
#include "WoW/Common/ComponentCore/CharacterComponent.h"
#include "WoW/Common/ComponentCore/ComponentUtils.h"
#include "WoW/Source/DB/DBClient/DBClient.h"
#include "WoW/Source/DB/Rec/CharHairGeosetsRec.h"
#include "WoW/Source/DB/Rec/CharSectionsRec.h"
#include "WoW/Source/DB/Rec/CharacterFacialHairStylesRec.h"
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
    bool m_ignoreBake = false;
};

static std::unordered_map<uint64_t, Look> s_overrides;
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

// CustomizationEditor_SetUnit(unit, { skin, face, hairStyle, hairColor, facialHair, ignoreBake }) -> ok, error. Client only, missing keys keep the unit's own choice.
static int32_t Script_SetUnit(lua_State* L) {
    CGUnit_C* unit = UnitArgument(L, 1);

    if (!unit || lua_type(L, 2) != LUA_TTABLE) {
        lua_pushboolean(L, false);
        lua_pushstring(L, "No such unit in view");
        return 2;
    }

    if (!unit->m_characterComponent) {
        lua_pushboolean(L, false);
        lua_pushstring(L, "The unit has no character model");
        return 2;
    }

    Look look;
    look.m_skin = IntField(L, 2, "skin", -1);
    look.m_face = IntField(L, 2, "face", -1);
    look.m_hairStyle = IntField(L, 2, "hairStyle", -1);
    look.m_hairColor = IntField(L, 2, "hairColor", -1);
    look.m_facialHair = IntField(L, 2, "facialHair", -1);
    lua_getfield(L, 2, "ignoreBake");
    look.m_ignoreBake = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);

    s_overrides[unit->m_obj->m_guid.m_guid] = look;
    Rebuild(unit);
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

    bool removed = s_overrides.erase(guid) > 0;

    if (removed && unit) {
        Rebuild(unit);
    }

    lua_pushboolean(L, removed);
    return 1;
}

// CustomizationEditor_ClearAll() -> how many overrides were dropped.
static int32_t Script_ClearAll(lua_State* L) {
    size_t count = s_overrides.size();

    for (const auto& pair : s_overrides) {
        if (auto* unit = static_cast<CGUnit_C*>(ClntObjMgrObjectPtr(WOWGUID{ pair.first }, static_cast<OBJECT_TYPE>(TYPE_UNIT | TYPE_PLAYER), __FILE__, __LINE__))) {
            Rebuild(unit);
        }
    }

    s_overrides.clear();
    lua_pushnumber(L, static_cast<double>(count));
    return 1;
}

// CustomizationEditor_GetOverrides() -> { info, ... } of the overridden units in view, { guid, missing = true } for the rest.
static int32_t Script_GetOverrides(lua_State* L) {
    lua_createtable(L, static_cast<int32_t>(s_overrides.size()), 0);
    int32_t index = 0;

    for (const auto& pair : s_overrides) {
        auto* unit = static_cast<CGUnit_C*>(ClntObjMgrObjectPtr(WOWGUID{ pair.first }, static_cast<OBJECT_TYPE>(TYPE_UNIT | TYPE_PLAYER), __FILE__, __LINE__));

        if (unit) {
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

    if (look.m_ignoreBake) {
        data->m_flags &= ~ComponentData::NPC_SKIN;
        data->m_npcSkinTexture[0] = '\0';
    }

    return true;
}

}
