#ifndef HOT_FEATURES_ITEMROLLS_H
#define HOT_FEATURES_ITEMROLLS_H

#include <cstdint>

namespace HoT {
class Module;
}

namespace HoT::ItemRolls {

static const uint32_t NUM_DAMAGES = 2;
static const uint32_t NUM_STATS = 10;
static const uint32_t NUM_SCHOOLS = 7;
static const uint32_t STAT_GROUP_NAME_SIZE = 64;

struct Range {
    int32_t m_min;
    int32_t m_max;
    int32_t m_hone;
};

struct DamageRange {
    float m_lowMin;
    float m_lowMax;
    float m_highMin;
    float m_highMax;
    float m_baseMin;
    float m_baseMax;
};

struct StatRange {
    uint32_t m_index;
    uint32_t m_type;
    Range m_range;
};

struct Ranges {
    uint32_t m_version;
    bool m_hasArmor;
    Range m_armor;
    bool m_hasBlock;
    Range m_block;
    bool m_hasDamage[NUM_DAMAGES];
    DamageRange m_damage[NUM_DAMAGES];
    uint32_t m_numStats;
    StatRange m_stats[NUM_STATS];
    bool m_hasResist[NUM_SCHOOLS];
    Range m_resist[NUM_SCHOOLS];
    bool m_unavailable;
    char m_statGroup[STAT_GROUP_NAME_SIZE];
};

const Ranges* Get(int32_t itemId);

uint32_t GetVersion(int32_t itemId);

const Range* FindStat(const Ranges* ranges, uint32_t index, uint32_t type);

void AppendRange(char* text, uint32_t size, const Range& range);
void AppendRange(char* text, uint32_t size, float min, float max, float hone);
void AppendDamageRange(char* text, uint32_t size, const DamageRange& damage, float liveMin, float liveMax);

// Drops every item's roll seeds, they belong to the entries of the session that fetched them.
void Reset();

Module* GetModule();

}

#endif
