#include "HoT/Core/Modules.h"
#include "HoT/Features/Features.h"
#include "HoT/Lua/Script.h"
#include "HoT/Net/Handlers.h"
#include "HoT/Net/Opcodes.h"
#include "HoT/Net/Packet.h"

namespace HoT::CustomTutorial {

// Custom tutorials use the account tutorial bits 64-255; the server owns the flags.
static constexpr uint32_t FIRST_BIT = 64;
static constexpr uint32_t WORD_COUNT = 6;
static constexpr uint32_t END_BIT = FIRST_BIT + WORD_COUNT * 32;

static uint32_t s_words[WORD_COUNT] = {};

static bool IsSeen(uint32_t id) {
    if (id < FIRST_BIT || id >= END_BIT) {
        return false;
    }

    uint32_t bit = id - FIRST_BIT;
    return (s_words[bit / 32] & (1u << (bit % 32))) != 0;
}

static void SetSeen(uint32_t id) {
    if (id < FIRST_BIT || id >= END_BIT) {
        return;
    }

    uint32_t bit = id - FIRST_BIT;
    s_words[bit / 32] |= 1u << (bit % 32);
}

static uint32_t LuaId(lua_State* L) {
    if (lua_gettop(L) < 1 || !lua_isnumber(L, 1)) {
        return 0;
    }

    return static_cast<uint32_t>(lua_tonumber(L, 1));
}

// uint8 isNewAccount, uint8 word count, uint32 words from bit 64; fired as HOT_TUTORIAL_SYNC(isNewAccount).
static int32_t Packet_SMSG_HOT_TUTORIAL_SYNC(void* param, NETMESSAGE msgId, uint32_t time, CDataStore* msg) {
    uint32_t isNew = 0;

    {
        Net::Packet packet(msg);
        isNew = packet.GetUInt8();
        uint32_t count = packet.GetUInt8();

        for (uint32_t i = 0; i < count && packet.CanRead(4); i++) {
            uint32_t word = packet.GetUInt32();

            if (i < WORD_COUNT) {
                s_words[i] = word;
            }
        }
    }

    Lua::SignalEvent("HOT_TUTORIAL_SYNC", "%u", isNew);
    return 1;
}

// uint8 id, already flagged by the server; fired as HOT_TUTORIAL_SHOW(id).
static int32_t Packet_SMSG_HOT_TUTORIAL_SHOW(void* param, NETMESSAGE msgId, uint32_t time, CDataStore* msg) {
    uint32_t id = 0;

    {
        Net::Packet packet(msg);
        id = packet.GetUInt8();
    }

    SetSeen(id);
    Lua::SignalEvent("HOT_TUTORIAL_SHOW", "%u", id);
    return 1;
}

static int32_t Script_RequestCustomTutorialSync(lua_State* L) {
    Net::Packet packet(Net::CMSG_HOT_TUTORIAL_SYNC);
    packet.Send();
    return 0;
}

static int32_t Script_MarkCustomTutorialSeen(lua_State* L) {
    uint32_t id = LuaId(L);

    if (id <= FIRST_BIT || id >= END_BIT) {
        return 0;
    }

    SetSeen(id);

    Net::Packet packet(Net::CMSG_HOT_TUTORIAL_SEEN);
    packet.PutUInt8(static_cast<uint8_t>(id));
    packet.Send();
    return 0;
}

static int32_t Script_IsCustomTutorialSeen(lua_State* L) {
    lua_pushboolean(L, IsSeen(LuaId(L)) ? 1 : 0);
    return 1;
}

class CustomTutorialModule : public Module {
    public:
    const char* Name() const override {
        return "CustomTutorial";
    }

    void OnInitializeGlobal() override {
        Net::RegisterWorldHandler(Net::SMSG_HOT_TUTORIAL_SYNC, Packet_SMSG_HOT_TUTORIAL_SYNC);
        Net::RegisterWorldHandler(Net::SMSG_HOT_TUTORIAL_SHOW, Packet_SMSG_HOT_TUTORIAL_SHOW);

        Lua::RegisterFunction("RequestCustomTutorialSync", Script_RequestCustomTutorialSync);
        Lua::RegisterFunction("MarkCustomTutorialSeen", Script_MarkCustomTutorialSeen);
        Lua::RegisterFunction("IsCustomTutorialSeen", Script_IsCustomTutorialSeen);
    }

    // Back at character select; the next world session syncs again.
    void OnScriptsLoaded(Lua::State state) override {
        if (state == Lua::State::Glue) {
            for (uint32_t& word : s_words) {
                word = 0;
            }
        }
    }
};

Module* GetModule() {
    static CustomTutorialModule module;
    return &module;
}

}
