#include "HoT/Core/Modules.h"
#include "HoT/Features/Features.h"
#include "HoT/Lua/Script.h"
#include "HoT/Net/Handlers.h"
#include "HoT/Net/Opcodes.h"
#include "HoT/Net/Packet.h"

// The dungeon level a new instance would take from the player's group, sent by the server on every change
namespace HoT::GroupDungeonLevel {

static uint32_t s_dungeonLevel = 0;
static uint32_t s_raidLevel = 0;
static uint32_t s_averageItemLevel = 0;
static uint32_t s_countedMembers = 0;

static void Reset() {
    s_dungeonLevel = 0;
    s_raidLevel = 0;
    s_averageItemLevel = 0;
    s_countedMembers = 0;
}

static int32_t Packet_SMSG_GROUP_DUNGEON_LEVEL(void* param, NETMESSAGE msgId, uint32_t time, CDataStore* msg) {
    {
        Net::Packet packet(msg);
        s_dungeonLevel = packet.GetUInt32();
        s_raidLevel = packet.GetUInt32();
        s_averageItemLevel = packet.GetUInt32();
        s_countedMembers = packet.GetUInt8();
    }

    Lua::SignalEvent("HOT_GROUP_DUNGEON_LEVEL", "%u", s_dungeonLevel);
    return 1;
}

// dungeonLevel, raidLevel, averageItemLevel, countedMembers
static int32_t Script_GetGroupDungeonLevel(lua_State* L) {
    lua_pushnumber(L, s_dungeonLevel);
    lua_pushnumber(L, s_raidLevel);
    lua_pushnumber(L, s_averageItemLevel);
    lua_pushnumber(L, s_countedMembers);
    return 4;
}

class GroupDungeonLevelModule : public Module {
    public:
    const char* Name() const override {
        return "GroupDungeonLevel";
    }

    void OnInitializeGlobal() override {
        Net::RegisterWorldHandler(Net::SMSG_GROUP_DUNGEON_LEVEL, Packet_SMSG_GROUP_DUNGEON_LEVEL);

        Lua::RegisterFunction("GetGroupDungeonLevel", Script_GetGroupDungeonLevel);
    }

    void OnScriptsLoaded(Lua::State state) override {
        if (state == Lua::State::Glue) {
            Reset();
        }
    }
};

Module* GetModule() {
    static GroupDungeonLevelModule module;
    return &module;
}

}
