#ifndef WOW_SOURCE_GAME_GAMECLIENT_NAMECACHE_H
#define WOW_SOURCE_GAME_GAMECLIENT_NAMECACHE_H

#include <cstddef>
#include <cstdint>
#include "WoW/Source/Object/WGUID.h"
#include "WoW/Source/Game/Types.h"

class CDataStore;
constexpr uint32_t MAX_PLAYER_NAME_LENGTH = 48;

class NameCache {
    public:

    enum QUERY_RESULT : uint8_t {
        QUERY_RESULT_OK = 0,
        QUERY_RESULT_UNKNOWN_1 = 1,
        QUERY_RESULT_RETRY = 2,
        QUERY_RESULT_PLACEHOLDER = 3,
    };

    static const uint32_t s_cacheVersion = 5;

    struct DeclinedNames {
        /* 0000 */ char m_names[NUM_DECLENSIONS][64];
    };

    /* 0000 */ char m_name[48];
    /* 0030 */ NameCache::DeclinedNames* m_declinedNames;
    /* 0034 */ char m_realmName[256];
    /* 0134 */ uint32_t unused_0134;
    /* 0138 */ WOWGUID m_guid;
    /* 0140 */ uint32_t m_race;
    /* 0144 */ uint32_t m_sex;
    /* 0148 */ uint32_t m_class;
    // HoT: the subclass and item level come from the name query response.
    /* 014C */ uint32_t m_subClass;
    /* 0150 */ uint32_t m_itemLevel;

    NameCache();
    ~NameCache();
    NameCache& Copy(const NameCache& other);
    void Pack(CDataStore* msg);
    void Unpack(CDataStore* msg);
    char* FullName(char* buffer, uint32_t size);
};

#endif
