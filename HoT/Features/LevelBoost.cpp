#include "HoT/Core/Modules.h"
#include "HoT/Features/Features.h"
#include "HoT/Lua/Script.h"
#include "HoT/Net/Handlers.h"
#include "HoT/Net/Opcodes.h"
#include "HoT/Net/Packet.h"

// Stone level boost slider: the server sends the state, the slider sends the picked boost
namespace HoT::LevelBoost {

static uint32_t s_context = 0;
static uint32_t s_baseLevel = 0;
static uint32_t s_boost = 0;
static uint32_t s_maxBoost = 0;
static uint32_t s_lowestBest = 0;
static uint32_t s_ownBest = 0;
static uint32_t s_flags = 0;

static void Reset() {
    s_context = 0;
    s_baseLevel = 0;
    s_boost = 0;
    s_maxBoost = 0;
    s_lowestBest = 0;
    s_ownBest = 0;
    s_flags = 0;
}

static int32_t Packet_SMSG_LEVEL_BOOST_STATE(void* param, NETMESSAGE msgId, uint32_t time, CDataStore* msg) {
    {
        Net::Packet packet(msg);
        s_context = packet.GetUInt8();
        s_baseLevel = packet.GetUInt32();
        s_boost = packet.GetUInt32();
        s_maxBoost = packet.GetUInt32();
        s_lowestBest = packet.GetUInt32();
        s_ownBest = packet.GetUInt32();
        s_flags = packet.GetUInt8();
    }

    Lua::SignalEvent("HOT_LEVEL_BOOST_STATE", "%u", s_context);
    return 1;
}

// context, baseLevel, boost, maxBoost, lowestBest, ownBest, flags
static int32_t Script_GetLevelBoostState(lua_State* L) {
    lua_pushnumber(L, s_context);
    lua_pushnumber(L, s_baseLevel);
    lua_pushnumber(L, s_boost);
    lua_pushnumber(L, s_maxBoost);
    lua_pushnumber(L, s_lowestBest);
    lua_pushnumber(L, s_ownBest);
    lua_pushnumber(L, s_flags);
    return 7;
}

static int32_t Script_SetLevelBoost(lua_State* L) {
    if (!s_context || lua_gettop(L) < 1 || !lua_isnumber(L, 1)) {
        return 0;
    }

    double value = lua_tonumber(L, 1);
    uint32_t boost = value < 0.0 ? 0 : static_cast<uint32_t>(value);

    Net::Packet packet(Net::CMSG_LEVEL_BOOST_SET);
    packet.PutUInt8(static_cast<uint8_t>(s_context));
    packet.PutUInt32(boost);
    packet.Send();
    return 0;
}

class LevelBoostModule : public Module {
    public:
    const char* Name() const override {
        return "LevelBoost";
    }

    void OnInitializeGlobal() override {
        Net::RegisterWorldHandler(Net::SMSG_LEVEL_BOOST_STATE, Packet_SMSG_LEVEL_BOOST_STATE);

        Lua::RegisterFunction("GetLevelBoostState", Script_GetLevelBoostState);
        Lua::RegisterFunction("SetLevelBoost", Script_SetLevelBoost);
    }

    void OnScriptsLoaded(Lua::State state) override {
        if (state == Lua::State::Glue) {
            Reset();
        }
    }
};

Module* GetModule() {
    static LevelBoostModule module;
    return &module;
}

}
