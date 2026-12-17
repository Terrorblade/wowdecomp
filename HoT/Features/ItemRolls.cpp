#include "HoT/Features/ItemRolls.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <utility>
#include "Engine/Source/ConsoleBase/ConsoleVar.h"
#include "Engine/Source/Storm/H/storm.h"
#include "HoT/Core/CVars.h"
#include "HoT/Core/Modules.h"
#include "HoT/Features/ItemRollGen.h"
#include "HoT/Game/Session.h"
#include "HoT/Lua/Script.h"
#include "HoT/Net/Handlers.h"
#include "HoT/Net/Opcodes.h"
#include "HoT/Net/Packet.h"
#include "WoW/Source/DB/DBClient/DBCacheInstances.h"
#include "WoW/Source/ObjectMgrClient/ObjectMgrClient.h"
#include "WoW/Source/Ui/GameUI.h"

namespace HoT::ItemRolls {

static const uint32_t ITEM_QUERY_NOT_FOUND = 0x80000000;
static const char* const RANGE_FORMAT = " |cff808080(%d - %d)|r";
static const char* const RANGE_FORMAT_FLOAT = " |cff808080(%.1f - %.1f)|r";
static const char* const DAMAGE_RANGE_FORMAT = " |cff808080(%d-%d / %d-%d)|r";
static const char* const HONE_FORMAT = " |cff00ff00+%d|r";
static const char* const HONE_FORMAT_FLOAT = " |cff00ff00+%.1f|r";
static const char* const DAMAGE_HONE_FORMAT = " |cff00ff00+%d / +%d|r";
static const float MIN_SHOWN_FLOAT_HONE = 0.05f;
static const int8_t CONFIG_SECURITY_LEVEL = 3;

struct Entry {
    GenSeeds m_seeds;
    Ranges m_ranges;
    uint32_t m_computedConfig;
    bool m_received;
    bool m_found;
    bool m_pending;
    bool m_stale;
    bool m_computed;
    bool m_empty;
    bool m_notify;
};

static GenConfig s_config;
static std::unordered_map<int32_t, Entry> s_entries;
static uint32_t s_nextVersion = 1;
static CVar* s_alwaysShownCvar = nullptr;
static bool s_alwaysShown = false;

static bool IsAltDown() {
    return CGGameUI::IsKeyDown(KEY_LALT) || CGGameUI::IsKeyDown(KEY_RALT);
}

static void OnAlwaysShownChanged(const char* value) {
    s_alwaysShown = CVars::Bool(value);
}

static bool HasAny(const Ranges& ranges) {
    if (ranges.m_unavailable || ranges.m_statGroup[0] || ranges.m_hasArmor || ranges.m_hasBlock || ranges.m_numStats) {
        return true;
    }

    for (uint32_t d = 0; d < NUM_DAMAGES; d++) {
        if (ranges.m_hasDamage[d]) {
            return true;
        }
    }

    for (uint32_t s = 0; s < NUM_SCHOOLS; s++) {
        if (ranges.m_hasResist[s]) {
            return true;
        }
    }

    return false;
}

static void Compute(int32_t itemId, Entry& entry) {
    if (entry.m_computed && entry.m_computedConfig == s_config.m_version) {
        return;
    }

    const ItemStats_C* stats = g_itemDBCache.GetRecord(itemId, WOWGUID(), nullptr, nullptr, false);

    if (!stats) {
        return;
    }

    Ranges ranges = {};

    if (entry.m_seeds.m_rollAvailable) {
        ComputeRanges(s_config, entry.m_seeds, stats, ranges);
    } else {
        ranges.m_unavailable = true;
    }

    if (!entry.m_seeds.m_uniqueId) {
        auto group = s_config.m_groups.find(entry.m_seeds.m_statGroup);

        if (group != s_config.m_groups.end() && !group->second.m_name.empty()) {
            SStrCopy(ranges.m_statGroup, group->second.m_name.c_str(), sizeof(ranges.m_statGroup));
        }
    }

    entry.m_ranges = ranges;
    entry.m_ranges.m_version = s_nextVersion++;
    entry.m_empty = !HasAny(ranges);
    entry.m_computed = true;
    entry.m_computedConfig = s_config.m_version;
}

static Entry& Request(int32_t itemId) {
    Entry& entry = s_entries[itemId];

    if ((!entry.m_received || entry.m_stale) && !entry.m_pending && ClntObjMgrGetActivePlayer()) {
        entry.m_pending = true;
        Net::Packet(Net::CMSG_ITEM_ROLL_SEEDS_QUERY).PutUInt8(1).PutInt32(itemId).Send();
    }

    return entry;
}

static const Entry* Lookup(int32_t itemId) {
    if (itemId <= 0 || (!s_alwaysShown && !IsAltDown())) {
        return nullptr;
    }

    Entry& entry = Request(itemId);

    if (!entry.m_received || !entry.m_found || !s_config.m_loaded) {
        return nullptr;
    }

    Compute(itemId, entry);

    if (!entry.m_computed || entry.m_empty) {
        return nullptr;
    }

    return &entry;
}

const Ranges* Get(int32_t itemId) {
    const Entry* entry = Lookup(itemId);
    return entry ? &entry->m_ranges : nullptr;
}

uint32_t GetVersion(int32_t itemId) {
    const Entry* entry = Lookup(itemId);
    return entry ? entry->m_ranges.m_version : 0;
}

const Range* FindStat(const Ranges* ranges, uint32_t index, uint32_t type) {
    if (!ranges) {
        return nullptr;
    }

    for (uint32_t i = 0; i < ranges->m_numStats; i++) {
        const StatRange& stat = ranges->m_stats[i];

        if (stat.m_index == index && stat.m_type == type) {
            return &stat.m_range;
        }
    }

    return nullptr;
}

void AppendRange(char* text, uint32_t size, const Range& range) {
    uint32_t length = static_cast<uint32_t>(SStrLen(text));

    if (length + 1 < size) {
        SStrPrintf(text + length, size - length, RANGE_FORMAT, range.m_min, range.m_max);
    }

    length = static_cast<uint32_t>(SStrLen(text));

    if (range.m_hone > 0 && length + 1 < size) {
        SStrPrintf(text + length, size - length, HONE_FORMAT, range.m_hone);
    }
}

void AppendRange(char* text, uint32_t size, float min, float max, float hone) {
    uint32_t length = static_cast<uint32_t>(SStrLen(text));

    if (length + 1 < size) {
        SStrPrintf(text + length, size - length, RANGE_FORMAT_FLOAT, static_cast<double>(min), static_cast<double>(max));
    }

    length = static_cast<uint32_t>(SStrLen(text));

    if (hone >= MIN_SHOWN_FLOAT_HONE && length + 1 < size) {
        SStrPrintf(text + length, size - length, HONE_FORMAT_FLOAT, static_cast<double>(hone));
    }
}

static int32_t RoundDamageMin(float value) {
    return static_cast<int32_t>(value <= 0.0f ? value - 0.99995f : value);
}

static int32_t RoundDamageMax(float value) {
    return static_cast<int32_t>(value > 0.0f ? value + 0.99995f : value);
}

void AppendDamageRange(char* text, uint32_t size, const DamageRange& damage, float liveMin, float liveMax) {
    uint32_t length = static_cast<uint32_t>(SStrLen(text));

    if (length + 1 < size) {
        SStrPrintf(text + length, size - length, DAMAGE_RANGE_FORMAT, RoundDamageMin(damage.m_lowMin), RoundDamageMin(damage.m_highMin), RoundDamageMax(damage.m_lowMax), RoundDamageMax(damage.m_highMax));
    }

    int32_t honeMin = std::max(0, RoundDamageMin(liveMin) - RoundDamageMin(damage.m_baseMin));
    int32_t honeMax = std::max(0, RoundDamageMax(liveMax) - RoundDamageMax(damage.m_baseMax));
    length = static_cast<uint32_t>(SStrLen(text));

    if ((honeMin > 0 || honeMax > 0) && length + 1 < size) {
        SStrPrintf(text + length, size - length, DAMAGE_HONE_FORMAT, honeMin, honeMax);
    }
}

static bool Truncated(Net::Packet& packet) {
    return packet.Raw()->m_read > packet.Raw()->m_size;
}

static void ReadRates(Net::Packet& packet, std::unordered_map<uint32_t, float>& rates) {
    uint32_t count = packet.ClampCount(packet.GetUInt16(), 8);

    for (uint32_t i = 0; i < count; i++) {
        uint32_t key = packet.GetUInt32();
        rates[key] = packet.GetFloat();
    }
}

static void ReadStats(Net::Packet& packet, std::vector<uint32_t>& stats) {
    uint32_t count = packet.ClampCount(packet.GetUInt8(), 4);

    for (uint32_t i = 0; i < count; i++) {
        stats.push_back(packet.GetUInt32());
    }
}

static int32_t Packet_SMSG_ITEM_ROLL_CONFIG(void* param, NETMESSAGE msgId, uint32_t time, CDataStore* msg) {
    Net::Packet packet(msg);
    GenConfig config;
    config.m_version = packet.GetUInt32();
    config.m_poolMod = packet.GetFloat();
    config.m_lowBound = packet.GetFloat();
    config.m_highBound = packet.GetFloat();
    config.m_primaryMod = packet.GetFloat();
    config.m_secondaryMod = packet.GetFloat();
    config.m_lowLevelBoost = packet.GetFloat();
    config.m_softMaxItemLevel = packet.GetUInt32();
    config.m_hardMaxItemLevel = packet.GetUInt32();

    uint32_t qualityCount = packet.ClampCount(packet.GetUInt8(), 4);

    for (uint32_t i = 0; i < qualityCount; i++) {
        config.m_qualityStatMods.push_back(packet.GetFloat());
    }

    ReadRates(packet, config.m_statRates);
    ReadRates(packet, config.m_statLowLevelBoosts);
    ReadRates(packet, config.m_qualityMods);
    ReadRates(packet, config.m_slotMods);

    uint32_t slotCount = packet.ClampCount(packet.GetUInt16(), 12);

    for (uint32_t i = 0; i < slotCount; i++) {
        uint32_t quality = packet.GetUInt32();
        GenStatSlots& slots = config.m_statSlots[quality];
        slots.m_primary = packet.GetUInt32();
        slots.m_secondary = packet.GetUInt32();
    }

    uint32_t groupCount = packet.ClampCount(packet.GetUInt16(), 34);

    for (uint32_t i = 0; i < groupCount; i++) {
        GenGroup group;
        group.m_id = packet.GetInt32();
        group.m_mask = packet.GetUInt32();
        group.m_trinketGroup = packet.GetInt32();
        group.m_staminaMod = packet.GetFloat();

        for (float& mod : group.m_armorMods) {
            mod = packet.GetFloat();
        }

        ReadStats(packet, group.m_primaryStats);
        ReadStats(packet, group.m_secondaryStats);
        char name[STAT_GROUP_NAME_SIZE];
        packet.GetString(name, sizeof(name));
        group.m_name = name;
        int32_t id = group.m_id;
        config.m_groups[id] = std::move(group);
    }

    uint32_t legendaryCount = packet.ClampCount(packet.GetUInt16(), 18);

    for (uint32_t i = 0; i < legendaryCount; i++) {
        uint32_t id = packet.GetUInt32();
        GenLegendary& legendary = config.m_legendaries[id];
        legendary.m_primaryStatModifier = packet.GetFloat();
        legendary.m_secondaryStatModifier = packet.GetFloat();
        legendary.m_primaryStatCountMod = packet.GetInt8();
        legendary.m_secondaryStatCountMod = packet.GetInt8();
        legendary.m_statGroupOverride = packet.GetInt32();
    }

    uint32_t uniqueCount = packet.ClampCount(packet.GetUInt16(), 57);

    for (uint32_t i = 0; i < uniqueCount; i++) {
        uint32_t id = packet.GetUInt32();
        GenUnique& unique = config.m_uniques[id];
        unique.m_flags = packet.GetUInt32();
        unique.m_armorMin = packet.GetInt32();
        unique.m_armorMax = packet.GetInt32();
        unique.m_blockMin = packet.GetInt32();
        unique.m_blockMax = packet.GetInt32();
        unique.m_dmgMinLow = packet.GetFloat();
        unique.m_dmgMinHigh = packet.GetFloat();
        unique.m_dmgMaxLow = packet.GetFloat();
        unique.m_dmgMaxHigh = packet.GetFloat();
        unique.m_dmg2MinLow = packet.GetFloat();
        unique.m_dmg2MinHigh = packet.GetFloat();
        unique.m_dmg2MaxLow = packet.GetFloat();
        unique.m_dmg2MaxHigh = packet.GetFloat();

        uint32_t statCount = packet.ClampCount(packet.GetUInt8(), 16);

        for (uint32_t s = 0; s < statCount; s++) {
            GenUniqueStat stat;
            stat.m_idx = packet.GetUInt32();
            stat.m_type = packet.GetUInt32();
            stat.m_min = packet.GetInt32();
            stat.m_max = packet.GetInt32();
            unique.m_stats.push_back(stat);
        }
    }

    if (Truncated(packet)) {
        return 1;
    }

    if (packet.Remaining() >= 2) {
        uint32_t flagCount = packet.ClampCount(packet.GetUInt16(), 8);

        for (uint32_t i = 0; i < flagCount; i++) {
            int32_t id = packet.GetInt32();
            uint32_t flags = packet.GetUInt32();
            auto group = config.m_groups.find(id);

            if (group != config.m_groups.end()) {
                group->second.m_flags = flags;
            }
        }

        if (Truncated(packet)) {
            return 1;
        }
    }

    if (s_config.m_loaded && s_config.m_version != config.m_version) {
        for (auto& [id, entry] : s_entries) {
            if (entry.m_received) {
                entry.m_stale = true;
                entry.m_computed = false;
            }
        }
    }

    config.m_loaded = true;
    s_config = std::move(config);
    return 1;
}

static int32_t Packet_SMSG_ITEM_ROLL_SEEDS(void* param, NETMESSAGE msgId, uint32_t time, CDataStore* msg) {
    Net::Packet packet(msg);
    packet.GetUInt32();
    uint32_t count = packet.GetUInt8();

    for (uint32_t i = 0; i < count && packet.CanRead(5); i++) {
        int32_t itemId = packet.GetInt32();
        bool found = packet.GetUInt8() != 0;
        GenSeeds seeds = {};

        if (found) {
            seeds.m_statSeed = packet.GetUInt32();
            seeds.m_statValueSeed = packet.GetUInt32();
            seeds.m_damageSeed = packet.GetUInt32();
            seeds.m_statGroup = packet.GetInt32();
            seeds.m_legendaryId = packet.GetUInt32();
            seeds.m_uniqueId = packet.GetUInt32();
            seeds.m_honeLevel = packet.GetUInt32();
            seeds.m_rollAvailable = packet.GetUInt8() != 0;

            uint32_t additionalCount = packet.ClampCount(packet.GetUInt8(), 4);

            for (uint32_t a = 0; a < additionalCount; a++) {
                seeds.m_additionalStats.push_back(packet.GetUInt32());
            }
        }

        if (Truncated(packet)) {
            break;
        }

        if (itemId <= 0) {
            continue;
        }

        Entry& entry = s_entries[itemId];
        entry.m_seeds = std::move(seeds);
        entry.m_received = true;
        entry.m_found = found;
        entry.m_pending = false;
        entry.m_stale = false;
        entry.m_computed = false;

        if (entry.m_notify) {
            entry.m_notify = false;
            Lua::SignalEvent("HOT_ITEM_STAT_GROUP_UPDATE", "%d", itemId);
        }
    }

    return 1;
}

static void Observe_SMSG_ITEM_QUERY_SINGLE_RESPONSE(uint32 opcode, CDataStore* msg) {
    uint32_t id = 0;
    msg->Get(id);

    auto it = s_entries.find(static_cast<int32_t>(id & ~ITEM_QUERY_NOT_FOUND));

    if (it != s_entries.end() && it->second.m_received) {
        it->second.m_stale = true;
        it->second.m_computed = false;
    }
}

static void SetNumberField(lua_State* L, const char* key, lua_Number value) {
    lua_pushnumber(L, value);
    lua_setfield(L, -2, key);
}

static void SetRatesField(lua_State* L, const char* key, const std::unordered_map<uint32_t, float>& rates) {
    lua_newtable(L);

    for (const auto& [id, rate] : rates) {
        lua_pushnumber(L, rate);
        lua_rawseti(L, -2, static_cast<int32_t>(id));
    }

    lua_setfield(L, -2, key);
}

template <typename T>
static void SetListField(lua_State* L, const char* key, const T* values, size_t count, int32_t firstIndex) {
    lua_newtable(L);

    for (size_t i = 0; i < count; i++) {
        lua_pushnumber(L, values[i]);
        lua_rawseti(L, -2, firstIndex + static_cast<int32_t>(i));
    }

    lua_setfield(L, -2, key);
}

// The server sends the config ahead of any seeds reply when this session's copy is missing or out of date.
static int32_t Script_RequestItemRollConfig(lua_State* L) {
    if (!Session::HasClearance(CONFIG_SECURITY_LEVEL)) {
        return 0;
    }

    Net::Packet(Net::CMSG_ITEM_ROLL_SEEDS_QUERY).PutUInt8(1).PutInt32(-1).Send();
    return 0;
}

static int32_t Script_GetItemRollConfig(lua_State* L) {
    if (!s_config.m_loaded || !Session::HasClearance(CONFIG_SECURITY_LEVEL)) {
        lua_pushnil(L);
        return 1;
    }

    lua_newtable(L);
    SetNumberField(L, "version", s_config.m_version);
    SetNumberField(L, "poolMod", s_config.m_poolMod);
    SetNumberField(L, "lowBound", s_config.m_lowBound);
    SetNumberField(L, "highBound", s_config.m_highBound);
    SetNumberField(L, "primaryMod", s_config.m_primaryMod);
    SetNumberField(L, "secondaryMod", s_config.m_secondaryMod);
    SetNumberField(L, "lowLevelBoost", s_config.m_lowLevelBoost);
    SetNumberField(L, "softMax", s_config.m_softMaxItemLevel);
    SetNumberField(L, "hardMax", s_config.m_hardMaxItemLevel);
    SetListField(L, "armorRates", s_config.m_qualityStatMods.data(), s_config.m_qualityStatMods.size(), 0);
    SetRatesField(L, "statRates", s_config.m_statRates);
    SetRatesField(L, "statBoosts", s_config.m_statLowLevelBoosts);
    SetRatesField(L, "qualityRates", s_config.m_qualityMods);
    SetRatesField(L, "slotRates", s_config.m_slotMods);

    lua_newtable(L);

    for (const auto& [quality, slots] : s_config.m_statSlots) {
        lua_newtable(L);
        SetNumberField(L, "primary", slots.m_primary);
        SetNumberField(L, "secondary", slots.m_secondary);
        lua_rawseti(L, -2, static_cast<int32_t>(quality));
    }

    lua_setfield(L, -2, "statSlots");
    lua_newtable(L);

    for (const auto& [id, group] : s_config.m_groups) {
        lua_newtable(L);
        SetNumberField(L, "mask", group.m_mask);
        SetNumberField(L, "flags", group.m_flags);
        SetNumberField(L, "trinketGroup", group.m_trinketGroup);
        SetNumberField(L, "stamina", group.m_staminaMod);
        SetListField(L, "armor", group.m_armorMods, 4, 1);
        SetListField(L, "primary", group.m_primaryStats.data(), group.m_primaryStats.size(), 1);
        SetListField(L, "secondary", group.m_secondaryStats.data(), group.m_secondaryStats.size(), 1);
        lua_rawseti(L, -2, id);
    }

    lua_setfield(L, -2, "groups");
    return 1;
}

static int32_t ItemIdFromArg(lua_State* L, int32_t index) {
    if (lua_isnumber(L, index)) {
        return static_cast<int32_t>(lua_tonumber(L, index));
    }

    const char* text = lua_isstring(L, index) ? lua_tolstring(L, index, nullptr) : nullptr;
    const char* link = text ? std::strstr(text, "item:") : nullptr;
    return link ? static_cast<int32_t>(std::strtol(link + 5, nullptr, 10)) : 0;
}

static int32_t Script_GetItemStatGroup(lua_State* L) {
    int32_t itemId = ItemIdFromArg(L, 1);

    if (itemId <= 0) {
        return 0;
    }

    Entry& entry = Request(itemId);

    if (!entry.m_received || entry.m_stale) {
        entry.m_notify = true;
    }

    if (!entry.m_received || !entry.m_found || entry.m_seeds.m_uniqueId || !s_config.m_loaded) {
        return 0;
    }

    auto group = s_config.m_groups.find(entry.m_seeds.m_statGroup);

    if (group == s_config.m_groups.end()) {
        return 0;
    }

    lua_pushnumber(L, group->first);
    lua_pushstring(L, group->second.m_name.c_str());
    return 2;
}

static int32_t Script_GetItemRollRangesAlwaysShown(lua_State* L) {
    lua_pushboolean(L, s_alwaysShown);
    return 1;
}

static int32_t Script_SetItemRollRangesAlwaysShown(lua_State* L) {
    if (s_alwaysShownCvar) {
        s_alwaysShownCvar->Set(lua_toboolean(L, 1) ? "1" : "0", true, false, false, true);
    }

    return 0;
}

class ItemRollsModule : public Module {
    public:
    const char* Name() const override {
        return "ItemRolls";
    }

    void OnInitializeGlobal() override {
        Net::RegisterWorldHandler(Net::SMSG_ITEM_ROLL_CONFIG, Packet_SMSG_ITEM_ROLL_CONFIG);
        Net::RegisterWorldHandler(Net::SMSG_ITEM_ROLL_SEEDS, Packet_SMSG_ITEM_ROLL_SEEDS);
        Net::RegisterObserver(SMSG_ITEM_QUERY_SINGLE_RESPONSE, Observe_SMSG_ITEM_QUERY_SINGLE_RESPONSE);

        Lua::RegisterFunction("RequestItemRollConfig", Script_RequestItemRollConfig);
        Lua::RegisterFunction("GetItemRollConfig", Script_GetItemRollConfig);
        Lua::RegisterFunction("GetItemStatGroup", Script_GetItemStatGroup);
        Lua::RegisterFunction("GetItemRollRangesAlwaysShown", Script_GetItemRollRangesAlwaysShown);
        Lua::RegisterFunction("SetItemRollRangesAlwaysShown", Script_SetItemRollRangesAlwaysShown);

        s_alwaysShownCvar = CVars::Register("itemRollRangesAlwaysShown", "Show item roll ranges in tooltips without holding alt.", "0", OnAlwaysShownChanged);
    }

    void OnEnterWorld() override {
        Reset();
    }
};

void Reset() {
    s_entries.clear();
}

Module* GetModule() {
    static ItemRollsModule module;
    return &module;
}

}
