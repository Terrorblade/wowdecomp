#include <string>
#include <utility>
#include <vector>
#include "HoT/Core/Modules.h"
#include "HoT/Features/Features.h"
#include "HoT/Lua/Script.h"
#include "HoT/Net/Handlers.h"
#include "HoT/Net/Opcodes.h"
#include "HoT/Net/Packet.h"

namespace HoT::Codex {

enum Category {
    CATEGORY_LEGENDARY,
    CATEGORY_UNIQUE,
    NUM_CATEGORIES
};

struct Effect {
    uint32_t spellId = 0;
    uint32_t trigger = 0;
};

struct ItemType {
    int32_t itemClass = -1;
    int32_t subClass = -1;
    int32_t inventoryType = -1;
};

struct Damage {
    float minLow = 0.0f;
    float minHigh = 0.0f;
    float maxLow = 0.0f;
    float maxHigh = 0.0f;
    uint32_t school = 0;
};

struct Stat {
    uint32_t type = 0;
    int32_t minValue = 0;
    int32_t maxValue = 0;
};

struct Entry {
    std::string name;
    std::string flavor;
    std::string finderName;
    uint32_t finderTime = 0;
    uint32_t minItemLevel = 0;
    uint32_t maxItemLevel = 0;
    uint32_t quality = 0;
    uint32_t displayId = 0;
    uint32_t sourceFlags = 0;
    uint32_t catalystMask = 0;
    std::vector<Effect> effects;
    std::vector<ItemType> types;
    uint32_t armorMin = 0;
    uint32_t armorMax = 0;
    uint32_t blockMin = 0;
    uint32_t blockMax = 0;
    uint32_t delayMin = 0;
    uint32_t delayMax = 0;
    uint32_t sockets[3] = {};
    std::vector<Damage> damages;
    std::vector<Stat> stats;
};

static std::vector<std::string> s_catalysts;
static std::vector<ItemType> s_itemTypes;
static std::vector<Entry> s_entries[NUM_CATEGORIES];
static uint32_t s_undiscovered[NUM_CATEGORIES] = {};
static std::vector<std::string> s_undiscoveredNames[NUM_CATEGORIES];

static void Reset() {
    s_catalysts.clear();
    s_itemTypes.clear();

    for (uint32_t i = 0; i < NUM_CATEGORIES; i++) {
        s_entries[i].clear();
        s_undiscovered[i] = 0;
        s_undiscoveredNames[i].clear();
    }
}

static uint32_t LuaIndex(lua_State* L, int32_t arg) {
    if (lua_gettop(L) < arg || !lua_isnumber(L, arg)) {
        return 0;
    }

    double value = lua_tonumber(L, arg);
    return value < 1.0 ? 0 : static_cast<uint32_t>(value);
}

static const Entry* LuaEntry(lua_State* L) {
    uint32_t category = LuaIndex(L, 1);
    uint32_t index = LuaIndex(L, 2);

    if (!category || category > NUM_CATEGORIES || !index || index > s_entries[category - 1].size()) {
        return nullptr;
    }

    return &s_entries[category - 1][index - 1];
}

static void ReadHeader(Net::Packet& packet, Entry& entry) {
    char text[2048] = {};
    packet.GetString(text, sizeof(text));
    entry.name = text;
    packet.GetString(text, sizeof(text));
    entry.flavor = text;
    packet.GetString(text, sizeof(text));
    entry.finderName = text;
    entry.finderTime = packet.GetUInt32();
    entry.minItemLevel = packet.GetUInt16();
    entry.maxItemLevel = packet.GetUInt16();
}

static void ReadEffects(Net::Packet& packet, Entry& entry) {
    uint32_t count = packet.ClampCount(packet.GetUInt8(), 5);
    entry.effects.reserve(count);

    for (uint32_t i = 0; i < count; i++) {
        Effect effect;
        effect.spellId = packet.GetUInt32();
        effect.trigger = packet.GetUInt8();
        entry.effects.push_back(effect);
    }
}

static void ReadItemStats(Net::Packet& packet, Entry& entry) {
    entry.armorMin = packet.GetUInt32();
    entry.armorMax = packet.GetUInt32();
    entry.blockMin = packet.GetUInt32();
    entry.blockMax = packet.GetUInt32();
    entry.delayMin = packet.GetUInt32();
    entry.delayMax = packet.GetUInt32();

    for (uint32_t& socket : entry.sockets) {
        socket = packet.GetUInt8();
    }

    uint32_t damages = packet.ClampCount(packet.GetUInt8(), 17);
    entry.damages.reserve(damages);

    for (uint32_t i = 0; i < damages; i++) {
        Damage damage;
        damage.minLow = packet.GetFloat();
        damage.minHigh = packet.GetFloat();
        damage.maxLow = packet.GetFloat();
        damage.maxHigh = packet.GetFloat();
        damage.school = packet.GetUInt8();
        entry.damages.push_back(damage);
    }

    uint32_t stats = packet.ClampCount(packet.GetUInt8(), 10);
    entry.stats.reserve(stats);

    for (uint32_t i = 0; i < stats; i++) {
        Stat stat;
        stat.type = packet.GetUInt16();
        stat.minValue = packet.GetInt32();
        stat.maxValue = packet.GetInt32();
        entry.stats.push_back(stat);
    }
}

static ItemType ReadType(Net::Packet& packet) {
    ItemType type;
    type.itemClass = packet.GetInt8();
    type.subClass = packet.GetInt8();
    type.inventoryType = packet.GetInt8();
    return type;
}

static int32_t PushType(lua_State* L, const ItemType& type) {
    lua_pushnumber(L, type.itemClass);
    lua_pushnumber(L, type.subClass);
    lua_pushnumber(L, type.inventoryType);
    return 3;
}

static int32_t Packet_SMSG_CODEX_OPEN(void* param, NETMESSAGE msgId, uint32_t time, CDataStore* msg) {
    Reset();

    {
        Net::Packet packet(msg);
        char text[256] = {};

        uint32_t catalysts = packet.ClampCount(packet.GetUInt8(), 1);
        s_catalysts.reserve(catalysts);

        for (uint32_t i = 0; i < catalysts; i++) {
            packet.GetString(text, sizeof(text));
            s_catalysts.emplace_back(text);
        }

        uint32_t itemTypes = packet.ClampCount(packet.GetUInt16(), 3);
        s_itemTypes.reserve(itemTypes);

        for (uint32_t i = 0; i < itemTypes; i++) {
            s_itemTypes.push_back(ReadType(packet));
        }

        uint32_t legendaries = packet.ClampCount(packet.GetUInt16(), 18);
        s_entries[CATEGORY_LEGENDARY].reserve(legendaries);

        for (uint32_t i = 0; i < legendaries; i++) {
            Entry entry;
            ReadHeader(packet, entry);
            entry.quality = 5;
            entry.sourceFlags = packet.GetUInt8();
            entry.catalystMask = packet.GetUInt32();
            ReadEffects(packet, entry);

            uint32_t types = packet.ClampCount(packet.GetUInt8(), 3);
            entry.types.reserve(types);

            for (uint32_t j = 0; j < types; j++) {
                entry.types.push_back(ReadType(packet));
            }

            s_entries[CATEGORY_LEGENDARY].push_back(std::move(entry));
        }

        uint32_t uniques = packet.ClampCount(packet.GetUInt16(), 49);
        s_entries[CATEGORY_UNIQUE].reserve(uniques);

        for (uint32_t i = 0; i < uniques; i++) {
            Entry entry;
            ReadHeader(packet, entry);
            entry.displayId = packet.GetUInt32();
            entry.quality = packet.GetUInt8();
            entry.types.push_back(ReadType(packet));
            ReadEffects(packet, entry);
            ReadItemStats(packet, entry);
            s_entries[CATEGORY_UNIQUE].push_back(std::move(entry));
        }

        s_undiscovered[CATEGORY_LEGENDARY] = packet.GetUInt16();
        s_undiscovered[CATEGORY_UNIQUE] = packet.GetUInt16();

        uint32_t names = packet.ClampCount(s_undiscovered[CATEGORY_LEGENDARY], 1);
        s_undiscoveredNames[CATEGORY_LEGENDARY].reserve(names);

        for (uint32_t i = 0; i < names; i++) {
            packet.GetString(text, sizeof(text));
            s_undiscoveredNames[CATEGORY_LEGENDARY].emplace_back(text);
        }
    }

    Lua::SignalEvent("HOT_CODEX_OPEN", nullptr);
    return 1;
}

static int32_t Script_GetCodexInfo(lua_State* L) {
    lua_pushnumber(L, static_cast<double>(s_entries[CATEGORY_LEGENDARY].size()));
    lua_pushnumber(L, static_cast<double>(s_entries[CATEGORY_UNIQUE].size()));
    lua_pushnumber(L, s_undiscovered[CATEGORY_LEGENDARY]);
    lua_pushnumber(L, s_undiscovered[CATEGORY_UNIQUE]);
    return 4;
}

static int32_t Script_GetCodexCatalyst(lua_State* L) {
    uint32_t index = LuaIndex(L, 1);

    if (!index || index > s_catalysts.size()) {
        return 0;
    }

    lua_pushstring(L, s_catalysts[index - 1].c_str());
    return 1;
}

static int32_t Script_GetCodexItemType(lua_State* L) {
    uint32_t index = LuaIndex(L, 1);

    if (!index || index > s_itemTypes.size()) {
        return 0;
    }

    return PushType(L, s_itemTypes[index - 1]);
}

static int32_t Script_GetCodexEntryInfo(lua_State* L) {
    const Entry* entry = LuaEntry(L);

    if (!entry) {
        return 0;
    }

    lua_pushstring(L, entry->name.c_str());
    lua_pushnumber(L, entry->quality);
    lua_pushnumber(L, entry->displayId);
    lua_pushnumber(L, entry->sourceFlags);
    lua_pushnumber(L, entry->catalystMask);
    lua_pushnumber(L, static_cast<double>(entry->effects.size()));
    lua_pushnumber(L, static_cast<double>(entry->types.size()));
    lua_pushnumber(L, entry->minItemLevel);
    lua_pushnumber(L, entry->maxItemLevel);
    lua_pushstring(L, entry->finderName.c_str());
    lua_pushnumber(L, entry->finderTime);
    lua_pushstring(L, entry->flavor.c_str());
    return 12;
}

static int32_t Script_GetCodexEntryEffect(lua_State* L) {
    const Entry* entry = LuaEntry(L);
    uint32_t index = LuaIndex(L, 3);

    if (!entry || !index || index > entry->effects.size()) {
        return 0;
    }

    const Effect& effect = entry->effects[index - 1];
    lua_pushnumber(L, effect.spellId);
    lua_pushnumber(L, effect.trigger);
    return 2;
}

static int32_t Script_GetCodexEntryType(lua_State* L) {
    const Entry* entry = LuaEntry(L);
    uint32_t index = LuaIndex(L, 3);

    if (!entry || !index || index > entry->types.size()) {
        return 0;
    }

    return PushType(L, entry->types[index - 1]);
}

static int32_t Script_GetCodexEntryItemStats(lua_State* L) {
    const Entry* entry = LuaEntry(L);

    if (!entry) {
        return 0;
    }

    lua_pushnumber(L, entry->armorMin);
    lua_pushnumber(L, entry->armorMax);
    lua_pushnumber(L, entry->blockMin);
    lua_pushnumber(L, entry->blockMax);
    lua_pushnumber(L, entry->delayMin);
    lua_pushnumber(L, entry->delayMax);

    for (uint32_t socket : entry->sockets) {
        lua_pushnumber(L, socket);
    }

    lua_pushnumber(L, static_cast<double>(entry->damages.size()));
    lua_pushnumber(L, static_cast<double>(entry->stats.size()));
    return 11;
}

static int32_t Script_GetCodexEntryDamage(lua_State* L) {
    const Entry* entry = LuaEntry(L);
    uint32_t index = LuaIndex(L, 3);

    if (!entry || !index || index > entry->damages.size()) {
        return 0;
    }

    const Damage& damage = entry->damages[index - 1];
    lua_pushnumber(L, damage.minLow);
    lua_pushnumber(L, damage.minHigh);
    lua_pushnumber(L, damage.maxLow);
    lua_pushnumber(L, damage.maxHigh);
    lua_pushnumber(L, damage.school);
    return 5;
}

static int32_t Script_GetCodexEntryStat(lua_State* L) {
    const Entry* entry = LuaEntry(L);
    uint32_t index = LuaIndex(L, 3);

    if (!entry || !index || index > entry->stats.size()) {
        return 0;
    }

    const Stat& stat = entry->stats[index - 1];
    lua_pushnumber(L, stat.type);
    lua_pushnumber(L, stat.minValue);
    lua_pushnumber(L, stat.maxValue);
    return 3;
}

static int32_t Script_GetCodexUndiscoveredName(lua_State* L) {
    uint32_t category = LuaIndex(L, 1);
    uint32_t index = LuaIndex(L, 2);

    if (!category || category > NUM_CATEGORIES || !index || index > s_undiscoveredNames[category - 1].size()) {
        return 0;
    }

    lua_pushstring(L, s_undiscoveredNames[category - 1][index - 1].c_str());
    return 1;
}

class CodexModule : public Module {
    public:
    const char* Name() const override {
        return "Codex";
    }

    void OnInitializeGlobal() override {
        Net::RegisterWorldHandler(Net::SMSG_CODEX_OPEN, Packet_SMSG_CODEX_OPEN);

        Lua::RegisterFunction("GetCodexInfo", Script_GetCodexInfo);
        Lua::RegisterFunction("GetCodexCatalyst", Script_GetCodexCatalyst);
        Lua::RegisterFunction("GetCodexItemType", Script_GetCodexItemType);
        Lua::RegisterFunction("GetCodexEntryInfo", Script_GetCodexEntryInfo);
        Lua::RegisterFunction("GetCodexEntryEffect", Script_GetCodexEntryEffect);
        Lua::RegisterFunction("GetCodexEntryType", Script_GetCodexEntryType);
        Lua::RegisterFunction("GetCodexEntryItemStats", Script_GetCodexEntryItemStats);
        Lua::RegisterFunction("GetCodexEntryDamage", Script_GetCodexEntryDamage);
        Lua::RegisterFunction("GetCodexEntryStat", Script_GetCodexEntryStat);
        Lua::RegisterFunction("GetCodexUndiscoveredName", Script_GetCodexUndiscoveredName);
    }

    void OnScriptsLoaded(Lua::State state) override {
        if (state == Lua::State::Glue) {
            Reset();
        }
    }
};

Module* GetModule() {
    static CodexModule module;
    return &module;
}

}
