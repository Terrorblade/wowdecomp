#include "HoT/Core/Modules.h"
#include "HoT/Features/Features.h"
#include "HoT/Net/Handlers.h"
#include "HoT/Net/Opcodes.h"
#include "HoT/Net/Packet.h"
#include "WoW/Source/Ui/GuildInfo.h"

#include <cstdlib>
#include <unordered_map>

// The roster packet stops at level 255. The server sends higher item levels right after it.
namespace HoT::GuildItemLevel {

static int32_t Packet_SMSG_GUILD_ITEM_LEVELS(void* param, NETMESSAGE msgId, uint32_t time, CDataStore* msg) {
    constexpr uint32 wireSize = 8 + 2;
    std::unordered_map<uint64_t, uint16_t> levels;

    {
        Net::Packet packet(msg);
        uint32 count = packet.GetUInt32();
        count = packet.ClampCount(count, wireSize);

        for (uint32 i = 0; i < count; i++) {
            uint64_t guid = packet.GetUInt64();
            levels[guid] = packet.GetUInt16();
        }
    }

    for (uint32_t i = 0; i < CGGuildInfo::m_numMembers; i++) {
        GuildMemberInfo* member = CGGuildInfo::m_roster.m_data[i];
        auto found = levels.find(member->m_guid.m_guid);

        if (found != levels.end()) {
            member->m_level = found->second;
        }
    }

    // The roster was already sorted and shown with the capped levels
    if (CGGuildInfo::m_numMembers) {
        qsort(CGGuildInfo::m_roster.m_data, CGGuildInfo::m_numMembers, sizeof(GuildMemberInfo*), QSortRoster);
    }

    UpdateGuildRoster(0);
    return 1;
}

class GuildItemLevelModule : public Module {
    public:
    const char* Name() const override {
        return "GuildItemLevel";
    }

    void OnInitializeGlobal() override {
        Net::RegisterWorldHandler(Net::SMSG_GUILD_ITEM_LEVELS, Packet_SMSG_GUILD_ITEM_LEVELS);
    }
};

Module* GetModule() {
    static GuildItemLevelModule module;
    return &module;
}

}
