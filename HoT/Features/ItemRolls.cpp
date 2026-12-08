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
#include "WoW/Source/Object/ItemStats.h"
#include "WoW/Source/ObjectMgrClient/ObjectMgrClient.h"
#include "WoW/Source/Ui/GameUI.h"

namespace HoT::ItemRolls {

static const uint32_t ITEM_QUERY_NOT_FOUND = 0x80000000;
static const char* const CATALYST_PREFIX = "Catalyst of the ";
static const char* const RANGE_FORMAT = " |cff808080(%d - %d)|r";
static const char* const RANGE_FORMAT_FLOAT = " |cff808080(%.1f - %.1f)|r";
static const char* const DAMAGE_RANGE_FORMAT = " |cff808080(%d-%d / %d-%d)|r";
static const char* const HONE_FORMAT = " |cff00ff00+%d|r";
static const char* const HONE_FORMAT_FLOAT = " |cff00ff00+%.1f|r";
static const char* const DAMAGE_HONE_FORMAT = " |cff00ff00+%d / +%d|r";
static const float MIN_SHOWN_FLOAT_HONE = 0.05f;
static const int8_t CONFIG_SECURITY_LEVEL = 3;

struct Entry {
    Ranges m_ranges;
    uint32_t m_computedConfig;
    bool m_computed;
    bool m_empty;
};

static GenConfig s_config;
static std::unordered_map<int32_t, Entry> s_entries;
static uint32_t s_nextVersion = 1;
static bool s_configRequested = false;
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

// The server sends the config once per session and pushes it again when it changes.
static void RequestConfig() {
    if (!s_configRequested && ClntObjMgrGetActivePlayer()) {
        s_configRequested = true;
        Net::Packet(Net::CMSG_ITEM_ROLL_CONFIG_QUERY).Send();
    }
}

// Fires when an item or catalyst record asked for here arrives, param is the item the caller wanted.
static void OnItemRecordLoaded(int32_t id, const WOWGUID& guid, void* param, bool success) {
    int32_t itemId = static_cast<int32_t>(reinterpret_cast<intptr_t>(param));
    s_entries.erase(itemId);

    if (success) {
        Lua::SignalEvent("HOT_ITEM_STAT_GROUP_UPDATE", "%d", itemId);
    }
}

static const ItemStats_C* GetItemRecord(int32_t itemId, int32_t requester) {
    return g_itemDBCache.GetRecord(itemId, WOWGUID(), OnItemRecordLoaded, reinterpret_cast<void*>(static_cast<intptr_t>(requester)), true);
}

// The catalyst item name without "Catalyst of the ", false while the catalyst record is on its way.
static bool GetStatGroupName(const ItemVirtualData& data, int32_t itemId, char* buffer, uint32_t size) {
    buffer[0] = '\0';

    if (data.m_catalystItemId) {
        const ItemStats_C* catalyst = GetItemRecord(static_cast<int32_t>(data.m_catalystItemId), itemId);

        if (!catalyst) {
            return false;
        }

        const char* name = catalyst->GetName(0);

        if (name) {
            size_t prefix = std::strlen(CATALYST_PREFIX);
            SStrCopy(buffer, std::strncmp(name, CATALYST_PREFIX, prefix) ? name : name + prefix, size);
            return true;
        }
    }

    auto group = s_config.m_groups.find(data.m_statGroup);

    if (group != s_config.m_groups.end()) {
        SStrCopy(buffer, group->second.m_name.c_str(), size);
    }

    return true;
}

static GenSeeds SeedsFrom(const ItemVirtualData& data) {
    GenSeeds seeds = {};
    seeds.m_statSeed = data.m_statSeed;
    seeds.m_statValueSeed = data.m_statValueSeed;
    seeds.m_damageSeed = data.m_damageSeed;
    seeds.m_statGroup = data.m_statGroup;
    seeds.m_legendaryId = data.m_legendaryId;
    seeds.m_uniqueId = data.m_uniqueId;
    seeds.m_honeLevel = data.m_honeLevel;
    seeds.m_rollAvailable = data.m_rollAvailable != 0;
    seeds.m_additionalStats.assign(data.m_additionalStats, data.m_additionalStats + std::min(data.m_numAdditionalStats, ItemVirtualData::MAX_ADDITIONAL_STATS));
    return seeds;
}

static void Compute(int32_t itemId, const ItemStats_C* stats, Entry& entry) {
    const ItemVirtualData& data = stats->m_virtual;
    Ranges ranges = {};

    if (data.m_rollAvailable) {
        ComputeRanges(s_config, SeedsFrom(data), stats, ranges);
    } else {
        ranges.m_unavailable = true;
    }

    if (!data.m_uniqueId) {
        GetStatGroupName(data, itemId, ranges.m_statGroup, sizeof(ranges.m_statGroup));
    }

    entry.m_ranges = ranges;
    entry.m_ranges.m_version = s_nextVersion++;
    entry.m_empty = !HasAny(ranges);
    entry.m_computed = true;
    entry.m_computedConfig = s_config.m_version;
}

static const Entry* Lookup(int32_t itemId) {
    if (itemId <= 0 || (!s_alwaysShown && !IsAltDown())) {
        return nullptr;
    }

    const ItemStats_C* stats = g_itemDBCache.GetRecord(itemId, WOWGUID(), nullptr, nullptr, false);

    if (!stats || !stats->m_virtual.m_isVirtual) {
        return nullptr;
    }

    if (!s_config.m_loaded) {
        RequestConfig();
        return nullptr;
    }

    Entry& entry = s_entries[itemId];

    if (!entry.m_computed || entry.m_computedConfig != s_config.m_version) {
        Compute(itemId, stats, entry);
    }

    return entry.m_empty ? nullptr : &entry;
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

    if (s_config.m_version != config.m_version) {
        s_entries.clear();
    }

    config.m_loaded = true;
    s_config = std::move(config);
    return 1;
}

// A hone or reroll resends the item record, so the cached ranges go.
static void Observe_SMSG_ITEM_QUERY_SINGLE_RESPONSE(uint32 opcode, CDataStore* msg) {
    uint32_t id = 0;
    msg->Get(id);
    s_entries.erase(static_cast<int32_t>(id & ~ITEM_QUERY_NOT_FOUND));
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

// The server answers only when this session's copy is missing or out of date.
static int32_t Script_RequestItemRollConfig(lua_State* L) {
    if (!Session::HasClearance(CONFIG_SECURITY_LEVEL)) {
        return 0;
    }

    Net::Packet(Net::CMSG_ITEM_ROLL_CONFIG_QUERY).Send();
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

    const ItemStats_C* stats = GetItemRecord(itemId, itemId);

    if (!stats || !stats->m_virtual.m_isVirtual || stats->m_virtual.m_uniqueId) {
        return 0;
    }

    char name[STAT_GROUP_NAME_SIZE];

    if (!GetStatGroupName(stats->m_virtual, itemId, name, sizeof(name))) {
        return 0;
    }

    lua_pushnumber(L, stats->m_virtual.m_statGroup);
    lua_pushstring(L, name);
    lua_pushnumber(L, stats->m_virtual.m_catalystItemId);
    return 3;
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
        Net::RegisterObserver(SMSG_ITEM_QUERY_SINGLE_RESPONSE, Observe_SMSG_ITEM_QUERY_SINGLE_RESPONSE);

        Lua::RegisterFunction("RequestItemRollConfig", Script_RequestItemRollConfig);
        Lua::RegisterFunction("GetItemRollConfig", Script_GetItemRollConfig);
        Lua::RegisterFunction("GetItemStatGroup", Script_GetItemStatGroup);
        Lua::RegisterFunction("GetItemRollRangesAlwaysShown", Script_GetItemRollRangesAlwaysShown);
        Lua::RegisterFunction("SetItemRollRangesAlwaysShown", Script_SetItemRollRangesAlwaysShown);

        s_alwaysShownCvar = CVars::Register("itemRollRangesAlwaysShown", "Show item roll ranges in tooltips without holding alt.", "0", OnAlwaysShownChanged);
    }

    void OnEnterWorld() override {
        s_entries.clear();

        if (!s_config.m_loaded) {
            s_configRequested = false;
        }
    }
};

Module* GetModule() {
    static ItemRollsModule module;
    return &module;
}

}
