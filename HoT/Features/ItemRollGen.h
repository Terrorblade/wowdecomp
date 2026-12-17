#ifndef HOT_FEATURES_ITEMROLLGEN_H
#define HOT_FEATURES_ITEMROLLGEN_H

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>
#include "HoT/Features/ItemRolls.h"

class ItemStats_C;

namespace HoT::ItemRolls {

struct GenGroup {
    int32_t m_id;
    uint32_t m_mask;
    uint32_t m_flags = 0;
    int32_t m_trinketGroup;
    float m_staminaMod;
    float m_armorMods[4];
    std::vector<uint32_t> m_primaryStats;
    std::vector<uint32_t> m_secondaryStats;
    std::string m_name;
};

struct GenLegendary {
    float m_primaryStatModifier;
    float m_secondaryStatModifier;
    int8_t m_primaryStatCountMod;
    int8_t m_secondaryStatCountMod;
    int32_t m_statGroupOverride;
};

struct GenUniqueStat {
    uint32_t m_idx;
    uint32_t m_type;
    int32_t m_min;
    int32_t m_max;
};

struct GenUnique {
    uint32_t m_flags;
    int32_t m_armorMin;
    int32_t m_armorMax;
    int32_t m_blockMin;
    int32_t m_blockMax;
    float m_dmgMinLow;
    float m_dmgMinHigh;
    float m_dmgMaxLow;
    float m_dmgMaxHigh;
    float m_dmg2MinLow;
    float m_dmg2MinHigh;
    float m_dmg2MaxLow;
    float m_dmg2MaxHigh;
    std::vector<GenUniqueStat> m_stats;
};

struct GenStatSlots {
    uint32_t m_primary;
    uint32_t m_secondary;
};

struct GenConfig {
    bool m_loaded = false;
    uint32_t m_version = 0;
    float m_poolMod = 0.0f;
    float m_lowBound = 0.0f;
    float m_highBound = 0.0f;
    float m_primaryMod = 0.0f;
    float m_secondaryMod = 0.0f;
    float m_lowLevelBoost = 0.0f;
    uint32_t m_softMaxItemLevel = 0;
    uint32_t m_hardMaxItemLevel = 0;
    std::vector<float> m_qualityStatMods;
    std::unordered_map<uint32_t, float> m_statRates;
    std::unordered_map<uint32_t, float> m_statLowLevelBoosts;
    std::unordered_map<uint32_t, float> m_qualityMods;
    std::unordered_map<uint32_t, float> m_slotMods;
    std::unordered_map<uint32_t, GenStatSlots> m_statSlots;
    std::unordered_map<int32_t, GenGroup> m_groups;
    std::unordered_map<uint32_t, GenLegendary> m_legendaries;
    std::unordered_map<uint32_t, GenUnique> m_uniques;
};

struct GenSeeds {
    uint32_t m_statSeed;
    uint32_t m_statValueSeed;
    uint32_t m_damageSeed;
    int32_t m_statGroup;
    uint32_t m_legendaryId;
    uint32_t m_uniqueId;
    uint32_t m_honeLevel;
    bool m_rollAvailable;
    std::vector<uint32_t> m_additionalStats;
};

bool ComputeRanges(const GenConfig& config, const GenSeeds& seeds, const ItemStats_C* stats, Ranges& out);

}

#endif
