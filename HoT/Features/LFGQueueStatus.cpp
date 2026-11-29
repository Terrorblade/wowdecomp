#include <string>
#include <vector>
#include "HoT/Core/Modules.h"
#include "HoT/Features/Features.h"
#include "HoT/Lua/Script.h"
#include "HoT/Net/Handlers.h"
#include "HoT/Net/Opcodes.h"
#include "HoT/Net/Packet.h"

namespace HoT::LFGQueueStatus {

static constexpr uint32_t MAX_ENTRIES = 100;
static constexpr uint32_t STRING_BUFFER = 128;

enum EntryFlags : uint8_t {
    ENTRY_FLAG_YOU = 0x01,
    ENTRY_FLAG_QUEUED = 0x02,
    ENTRY_FLAG_COMPARED = 0x04,
};

struct Member {
    uint8_t m_roles = 0;
    uint8_t m_class = 0;
    uint8_t m_subClass = 0;
    std::string m_name;
};

struct Entry {
    uint8_t m_flags = 0;
    uint32_t m_wait = 0;
    uint16_t m_itemLevel = 0;
    uint16_t m_range = 0;
    uint8_t m_caps[3] = {};
    uint8_t m_compat = 0;
    uint16_t m_dungeonCount = 0;
    uint16_t m_shared = 0;
    uint32_t m_eta = 0;
    std::vector<Member> m_members;
    std::vector<std::string> m_names;
};

static uint16_t s_supply[4] = {};
static std::vector<Entry> s_entries;

static void Reset() {
    for (uint16_t& value : s_supply) {
        value = 0;
    }
    s_entries.clear();
}

static uint32_t LuaIndex(lua_State* L, int32_t index) {
    if (lua_gettop(L) < index || !lua_isnumber(L, index)) {
        return 0;
    }

    return static_cast<uint32_t>(lua_tonumber(L, index));
}

static const Entry* FindEntry(lua_State* L, int32_t index) {
    uint32_t i = LuaIndex(L, index);

    if (i == 0 || i > s_entries.size()) {
        return nullptr;
    }

    return &s_entries[i - 1];
}

// uint16 supply[4], uint16 count, then per entry: flags, wait, itemLevel, range, caps[3], compat,
// dungeonCount, shared, eta, members { roles, class, subClass, name }, names { name }.
static int32_t Packet_SMSG_LFG_QUEUE_STATUS(void* param, NETMESSAGE msgId, uint32_t time, CDataStore* msg) {
    s_entries.clear();

    {
        Net::Packet packet(msg);
        char buffer[STRING_BUFFER];

        for (uint16_t& value : s_supply) {
            value = packet.GetUInt16();
        }

        uint32_t count = packet.GetUInt16();

        if (count > MAX_ENTRIES) {
            count = MAX_ENTRIES;
        }

        s_entries.reserve(count);

        for (uint32_t i = 0; i < count && packet.CanRead(1); i++) {
            Entry entry;
            entry.m_flags = packet.GetUInt8();
            entry.m_wait = packet.GetUInt32();
            entry.m_itemLevel = packet.GetUInt16();
            entry.m_range = packet.GetUInt16();

            for (uint8_t& cap : entry.m_caps) {
                cap = packet.GetUInt8();
            }

            entry.m_compat = packet.GetUInt8();
            entry.m_dungeonCount = packet.GetUInt16();
            entry.m_shared = packet.GetUInt16();
            entry.m_eta = packet.GetUInt32();

            entry.m_members.resize(packet.GetUInt8());

            for (Member& member : entry.m_members) {
                member.m_roles = packet.GetUInt8();
                member.m_class = packet.GetUInt8();
                member.m_subClass = packet.GetUInt8();
                packet.GetString(buffer, sizeof(buffer));
                member.m_name = buffer;
            }

            uint32_t names = packet.GetUInt8();
            entry.m_names.reserve(names);

            for (uint32_t n = 0; n < names; n++) {
                packet.GetString(buffer, sizeof(buffer));
                entry.m_names.emplace_back(buffer);
            }

            s_entries.push_back(std::move(entry));
        }
    }

    Lua::SignalEvent("HOT_LFG_QUEUE_STATUS_UPDATE", nullptr);
    return 1;
}

static int32_t Script_RequestLFGQueueStatus(lua_State* L) {
    Net::Packet packet(Net::CMSG_LFG_QUEUE_STATUS_REQUEST);
    packet.Send();
    return 0;
}

// Returns players, tanks, healers, damage: queued players able to take each role.
static int32_t Script_GetLFGQueueStatusSupply(lua_State* L) {
    for (uint16_t value : s_supply) {
        lua_pushnumber(L, value);
    }

    return 4;
}

static int32_t Script_GetNumLFGQueueStatusEntries(lua_State* L) {
    lua_pushnumber(L, static_cast<lua_Number>(s_entries.size()));
    return 1;
}

// Takes a 1 based index. Returns isYou, queued, compared, wait, itemLevel, range, tankSlots,
// healerSlots, damageSlots, compat, dungeonCount, shared, eta, numMembers, numNames.
static int32_t Script_GetLFGQueueStatusEntry(lua_State* L) {
    const Entry* entry = FindEntry(L, 1);

    if (!entry) {
        lua_pushnil(L);
        return 1;
    }

    lua_pushboolean(L, (entry->m_flags & ENTRY_FLAG_YOU) ? 1 : 0);
    lua_pushboolean(L, (entry->m_flags & ENTRY_FLAG_QUEUED) ? 1 : 0);
    lua_pushboolean(L, (entry->m_flags & ENTRY_FLAG_COMPARED) ? 1 : 0);
    lua_pushnumber(L, entry->m_wait);
    lua_pushnumber(L, entry->m_itemLevel);
    lua_pushnumber(L, entry->m_range);

    for (uint8_t cap : entry->m_caps) {
        lua_pushnumber(L, cap);
    }

    lua_pushnumber(L, entry->m_compat);
    lua_pushnumber(L, entry->m_dungeonCount);
    lua_pushnumber(L, entry->m_shared);
    lua_pushnumber(L, entry->m_eta);
    lua_pushnumber(L, static_cast<lua_Number>(entry->m_members.size()));
    lua_pushnumber(L, static_cast<lua_Number>(entry->m_names.size()));
    return 15;
}

// Takes (entryIndex, memberIndex). Returns roles, class, subClass, name (empty for other queuers).
static int32_t Script_GetLFGQueueStatusMember(lua_State* L) {
    const Entry* entry = FindEntry(L, 1);
    uint32_t index = LuaIndex(L, 2);

    if (!entry || index == 0 || index > entry->m_members.size()) {
        lua_pushnil(L);
        return 1;
    }

    const Member& member = entry->m_members[index - 1];
    lua_pushnumber(L, member.m_roles);
    lua_pushnumber(L, member.m_class);
    lua_pushnumber(L, member.m_subClass);
    lua_pushstring(L, member.m_name.c_str());
    return 4;
}

// Takes (entryIndex, nameIndex). Returns the dungeon name.
static int32_t Script_GetLFGQueueStatusDungeonName(lua_State* L) {
    const Entry* entry = FindEntry(L, 1);
    uint32_t index = LuaIndex(L, 2);

    if (!entry || index == 0 || index > entry->m_names.size()) {
        lua_pushnil(L);
        return 1;
    }

    lua_pushstring(L, entry->m_names[index - 1].c_str());
    return 1;
}

class LFGQueueStatusModule : public Module {
    public:
    const char* Name() const override {
        return "LFGQueueStatus";
    }

    void OnInitializeGlobal() override {
        Net::RegisterWorldHandler(Net::SMSG_LFG_QUEUE_STATUS, Packet_SMSG_LFG_QUEUE_STATUS);

        Lua::RegisterFunction("RequestLFGQueueStatus", Script_RequestLFGQueueStatus);
        Lua::RegisterFunction("GetLFGQueueStatusSupply", Script_GetLFGQueueStatusSupply);
        Lua::RegisterFunction("GetNumLFGQueueStatusEntries", Script_GetNumLFGQueueStatusEntries);
        Lua::RegisterFunction("GetLFGQueueStatusEntry", Script_GetLFGQueueStatusEntry);
        Lua::RegisterFunction("GetLFGQueueStatusMember", Script_GetLFGQueueStatusMember);
        Lua::RegisterFunction("GetLFGQueueStatusDungeonName", Script_GetLFGQueueStatusDungeonName);
    }

    // Back at character select, so the last world session's queue is stale.
    void OnScriptsLoaded(Lua::State state) override {
        if (state == Lua::State::Glue) {
            Reset();
        }
    }
};

Module* GetModule() {
    static LFGQueueStatusModule module;
    return &module;
}

}
