#include <string>
#include <vector>
#include "HoT/Core/Modules.h"
#include "HoT/Features/Features.h"
#include "HoT/Lua/Script.h"
#include "HoT/Net/Handlers.h"
#include "HoT/Net/Opcodes.h"
#include "HoT/Net/Packet.h"
#include "WoW/Source/ObjectMgrClient/ObjectMgrClient.h"

namespace HoT::Feast {

struct Serving {
    uint32_t item = 0;
    uint32_t spell = 0;
    std::string summary;
};

static uint64_t s_guid = 0;
static std::string s_name;
static uint32_t s_charges = 0;
static uint32_t s_maxCharges = 0;
static std::vector<Serving> s_servings;

static void Reset() {
    s_guid = 0;
    s_name.clear();
    s_charges = 0;
    s_maxCharges = 0;
    s_servings.clear();
}

static bool IsOpen() {
    return s_guid && ClntObjMgrObjectPtr(WOWGUID{ s_guid }, TYPE_GAMEOBJECT, __FILE__, __LINE__);
}

static uint32_t LuaIndex(lua_State* L) {
    if (lua_gettop(L) < 1 || !lua_isnumber(L, 1)) {
        return 0;
    }

    double value = lua_tonumber(L, 1);
    return value < 1.0 ? 0 : static_cast<uint32_t>(value);
}

static int32_t Packet_SMSG_FEAST_OPEN(void* param, NETMESSAGE msgId, uint32_t time, CDataStore* msg) {
    Reset();

    {
        Net::Packet packet(msg);
        char text[256] = {};

        s_guid = packet.GetUInt64();
        packet.GetString(text, sizeof(text));
        s_name = text;
        s_charges = packet.GetUInt8();
        s_maxCharges = packet.GetUInt8();

        uint32_t count = packet.GetUInt8();
        s_servings.reserve(count);

        for (uint32_t i = 0; i < count && packet.CanRead(8); i++) {
            Serving serving;
            serving.item = packet.GetUInt32();
            serving.spell = packet.GetUInt32();
            packet.GetString(text, sizeof(text));
            serving.summary = text;
            s_servings.push_back(std::move(serving));
        }
    }

    Lua::SignalEvent("HOT_FEAST_OPEN", "%u", static_cast<uint32_t>(s_servings.size()));
    return 1;
}

static int32_t Packet_SMSG_FEAST_CLOSE(void* param, NETMESSAGE msgId, uint32_t time, CDataStore* msg) {
    uint64_t guid = 0;

    {
        Net::Packet packet(msg);
        guid = packet.GetUInt64();
    }

    if (!s_guid || guid != s_guid) {
        return 1;
    }

    Reset();
    Lua::SignalEvent("HOT_FEAST_CLOSE", nullptr);
    return 1;
}

static int32_t Script_GetFeastInfo(lua_State* L) {
    if (!IsOpen()) {
        return 0;
    }

    lua_pushstring(L, s_name.c_str());
    lua_pushnumber(L, s_charges);
    lua_pushnumber(L, s_maxCharges);
    lua_pushnumber(L, static_cast<double>(s_servings.size()));
    return 4;
}

static int32_t Script_GetFeastServingInfo(lua_State* L) {
    uint32_t index = LuaIndex(L);

    if (!index || index > s_servings.size()) {
        return 0;
    }

    const Serving& serving = s_servings[index - 1];
    lua_pushnumber(L, serving.item);
    lua_pushnumber(L, serving.spell);
    lua_pushstring(L, serving.summary.c_str());
    return 3;
}

static int32_t Script_SelectFeastServing(lua_State* L) {
    uint32_t index = LuaIndex(L);

    if (!IsOpen() || !index || index > s_servings.size()) {
        return 0;
    }

    Net::Packet packet(Net::CMSG_FEAST_SELECT);
    packet.PutUInt64(s_guid);
    packet.PutUInt8(static_cast<uint8_t>(index));
    packet.Send();
    return 0;
}

static int32_t Script_CloseFeast(lua_State* L) {
    Reset();
    return 0;
}

class FeastModule : public Module {
    public:
    const char* Name() const override {
        return "Feast";
    }

    void OnInitializeGlobal() override {
        Net::RegisterWorldHandler(Net::SMSG_FEAST_OPEN, Packet_SMSG_FEAST_OPEN);
        Net::RegisterWorldHandler(Net::SMSG_FEAST_CLOSE, Packet_SMSG_FEAST_CLOSE);

        Lua::RegisterFunction("GetFeastInfo", Script_GetFeastInfo);
        Lua::RegisterFunction("GetFeastServingInfo", Script_GetFeastServingInfo);
        Lua::RegisterFunction("SelectFeastServing", Script_SelectFeastServing);
        Lua::RegisterFunction("CloseFeast", Script_CloseFeast);
    }

    void OnScriptsLoaded(Lua::State state) override {
        if (state == Lua::State::Glue) {
            Reset();
        }
    }
};

Module* GetModule() {
    static FeastModule module;
    return &module;
}

}
