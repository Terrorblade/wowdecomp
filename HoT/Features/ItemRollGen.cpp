#include "HoT/Features/ItemRollGen.h"
#include <algorithm>
#include <cmath>
#include <utility>
#include "WoW/Common/ComponentCore/Types.h"
#include "WoW/Common/ItemTypes.h"
#include "WoW/Source/Object/ItemStats.h"

namespace HoT::ItemRolls {

enum RollBias {
    ROLL_BIAS_NONE,
    ROLL_BIAS_LOW,
    ROLL_BIAS_HIGH,
};

enum RngStream : uint32_t {
    STREAM_BASE_STATS = 2,
    STREAM_STAT_LAYOUT = 8,
    STREAM_STAT_ROLL = 9,
    STREAM_STAT_SPECIAL = 10,
    STREAM_RESIST_PICK = 17,
    STREAM_TERTIARY = 18,
    STREAM_DAMAGE = 19,
    STREAM_ADDITIONAL_STAT = 20,
    STREAM_UNIQUE_STAT = 22,
    STREAM_UNIQUE_ARMOR = 24,
    STREAM_UNIQUE_BLOCK = 25,
    STREAM_UNIQUE_DAMAGE = 27,
    STREAM_UNIQUE_DAMAGE2 = 28,
    STREAM_CASTER_PICK = 30,
};

enum GenStat : uint32_t {
    STAT_STAMINA = 7,
    STAT_SPELL_POWER = 45,
    STAT_MAGIC_FIND = 49,
    STAT_LEECH = 50,
    STAT_MANA_LEECH = 51,
    STAT_CRIT_DAMAGE = 52,
    STAT_CRIT_HEALING = 53,
    STAT_PCT_ATK_POWER = 56,
    STAT_PCT_SPELL_DMG = 57,
    STAT_PCT_HEALING = 58,
    STAT_PCT_STR = 59,
    STAT_PCT_AGI = 60,
    STAT_PCT_INT = 62,
    STAT_PCT_SPI = 63,
    STAT_PCT_ALL_STAT = 64,
    STAT_PCT_RED_PHYS = 65,
    STAT_PCT_RED_MAGIC = 66,
    STAT_WEP_DMG_PCT = 68,
    STAT_ARMOR_PCT = 69,
    STAT_ADDITIONAL_SOCKET = 70,
    STAT_MOVEMENT_SPEED = 71,
    STAT_POTION_EFFECT = 72,
    STAT_MAX = 75,
    STAT_HOLY_RESIST = 5000,
    STAT_FIRE_RESIST = 5001,
    STAT_ARCANE_RESIST = 5005,
    STAT_RANDOM_RESIST = 5006,
};

enum GroupMask : uint32_t {
    MASK_INT_DPS = 2,
    MASK_SPI_DPS = 4,
    MASK_STR_DPS = 16,
    MASK_AGI_DPS = 32,
    MASK_INT = 1024,
    MASK_SPI = 2048,
    MASK_STR = 8192,
    MASK_AGI = 16384,
    MASK_CASTER = 32768,
    MASK_HEALING = 65536,
    MASK_TANK = 262144,
    MASK_DPS = 2097152,
};

enum GroupFlags : uint32_t {
    GROUP_FLAG_RANDOM_CASTER = 0x10,
    GROUP_FLAG_TWO_PRIMARIES = 0x80,
};

enum UniqueFlags : uint32_t {
    UNIQUE_FLAG_NO_HONE = 0x1,
    UNIQUE_FLAG_NO_ADDITIONAL_STATS = 0x2,
    UNIQUE_FLAG_IGNORE_STAT_CAPS = 0x4,
};

static const int32_t STAT_GROUP_ADDITIONAL_STAT = 19;
static const uint32_t ADDITIONAL_STAT_FOLLOW_GROUP = 0xFFFFFFFF;
static const uint32_t QUALITY_UNCOMMON = 2;
static const uint32_t QUALITY_RARE = 3;

class Rng {
    public:
    Rng(uint32_t seed, uint32_t stream, RollBias bias) : m_bias(bias) {
        this->m_inc = (static_cast<uint64_t>(Mix32(stream)) << 1) | 1ULL;
        this->m_state = 0;
        this->Next();
        this->m_state += Mix64(seed, stream);
        this->Next();
    }

    uint32_t Next() {
        uint64_t old = this->m_state;
        this->m_state = old * 6364136223846793005ULL + this->m_inc;
        uint32_t xorshifted = static_cast<uint32_t>(((old >> 18) ^ old) >> 27);
        uint32_t rot = static_cast<uint32_t>(old >> 59);
        return (xorshifted >> rot) | (xorshifted << ((0u - rot) & 31u));
    }

    uint32_t NextUInt(uint32_t min, uint32_t max) {
        if (min >= max) {
            return min;
        }

        uint64_t range = static_cast<uint64_t>(max) - static_cast<uint64_t>(min) + 1ULL;
        uint64_t product = static_cast<uint64_t>(this->Next()) * range;
        uint32_t low = static_cast<uint32_t>(product);

        if (low < range) {
            uint32_t threshold = static_cast<uint32_t>((static_cast<uint64_t>(1) << 32) % range);

            while (low < threshold) {
                product = static_cast<uint64_t>(this->Next()) * range;
                low = static_cast<uint32_t>(product);
            }
        }

        return min + static_cast<uint32_t>(product >> 32);
    }

    int32_t NextInt(int32_t min, int32_t max) {
        if (min >= max) {
            return min;
        }

        return min + static_cast<int32_t>(this->NextUInt(0, static_cast<uint32_t>(static_cast<int64_t>(max) - static_cast<int64_t>(min))));
    }

    float NextFloat(float min, float max) {
        float unit = static_cast<float>(this->Next() >> 8) * (1.0f / 16777216.0f);
        return min + (max - min) * unit;
    }

    bool Roll(uint32_t chance) {
        return this->NextUInt(1, 100) <= chance;
    }

    template <class T>
    void Shuffle(std::vector<T>& v) {
        if (v.size() < 2) {
            return;
        }

        for (size_t i = v.size() - 1; i > 0; --i) {
            size_t j = static_cast<size_t>(this->NextUInt(0, static_cast<uint32_t>(i)));

            if (i != j) {
                std::swap(v[i], v[j]);
            }
        }
    }

    float RollFloat(float min, float max) {
        return this->Biased(this->NextFloat(min, max), min, max);
    }

    uint32_t RollUInt(uint32_t min, uint32_t max) {
        return this->Biased(this->NextUInt(min, max), min, max);
    }

    int32_t RollInt(int32_t min, int32_t max) {
        return this->Biased(this->NextInt(min, max), min, max);
    }

    static uint32_t Mix32(uint32_t x) {
        x += 0x9E3779B9u;
        x = (x ^ (x >> 16)) * 0x21F0AAADu;
        x = (x ^ (x >> 15)) * 0x735A2D97u;
        return x ^ (x >> 15);
    }

    static uint32_t Mix32(uint32_t a, uint32_t b) {
        return Mix32(Mix32(a) ^ (b + 0x9E3779B9u + (a << 6) + (a >> 2)));
    }

    static uint64_t Mix64(uint32_t a, uint32_t b) {
        return (static_cast<uint64_t>(Mix32(a, b)) << 32) | static_cast<uint64_t>(Mix32(b, a));
    }

    private:
    template <class T>
    T Biased(T value, T min, T max) const {
        if (min > max) {
            std::swap(min, max);
        }

        if (this->m_bias == ROLL_BIAS_LOW) {
            return min;
        }

        if (this->m_bias == ROLL_BIAS_HIGH) {
            return max;
        }

        return value;
    }

    uint64_t m_state;
    uint64_t m_inc;
    RollBias m_bias;
};

struct WeaponProfile {
    uint32_t m_subClass;
    uint32_t m_delayMin;
    uint32_t m_delayMax;
    float m_coefficient;
    uint32_t m_minPctLow;
    uint32_t m_minPctHigh;
    uint32_t m_maxPctLow;
    uint32_t m_maxPctHigh;
};

static const WeaponProfile s_weaponProfiles[] = {
    { ITEM_SUBCLASS_WEAPON_SWORD2, 33, 37, 1.08f, 84, 86, 114, 116 },
    { ITEM_SUBCLASS_WEAPON_AXE2, 34, 38, 1.08f, 84, 86, 114, 116 },
    { ITEM_SUBCLASS_WEAPON_MACE2, 35, 39, 1.08f, 84, 86, 114, 116 },
    { ITEM_SUBCLASS_WEAPON_POLEARM, 32, 36, 1.08f, 84, 86, 114, 116 },
    { ITEM_SUBCLASS_WEAPON_STAFF, 29, 37, 1.08f, 84, 86, 114, 116 },
    { ITEM_SUBCLASS_WEAPON_SWORD, 22, 27, 0.83f, 83, 85, 115, 117 },
    { ITEM_SUBCLASS_WEAPON_AXE, 19, 26, 0.83f, 83, 85, 115, 117 },
    { ITEM_SUBCLASS_WEAPON_MACE, 24, 29, 0.83f, 83, 85, 115, 117 },
    { ITEM_SUBCLASS_WEAPON_FIST_WEAPON, 15, 22, 0.83f, 81, 83, 117, 119 },
    { ITEM_SUBCLASS_WEAPON_DAGGER, 14, 19, 0.83f, 81, 83, 117, 119 },
    { ITEM_SUBCLASS_WEAPON_BOW, 18, 22, 1.35f, 81, 83, 117, 119 },
    { ITEM_SUBCLASS_WEAPON_GUN, 26, 30, 1.35f, 83, 85, 115, 117 },
    { ITEM_SUBCLASS_WEAPON_CROSSBOW, 25, 29, 1.35f, 83, 85, 115, 117 },
    { ITEM_SUBCLASS_WEAPON_WAND, 16, 20, 1.20f, 81, 83, 117, 119 },
};

struct StatCap {
    float m_min;
    float m_max;
    bool m_legendaryScales;
    float m_hardMax;
};

struct Work {
    uint32_t m_class;
    uint32_t m_subClass;
    uint32_t m_inventoryType;
    uint32_t m_quality;
    uint32_t m_itemLevel;
    uint32_t m_delay;
    uint32_t m_baseArmor;
    uint32_t m_armor;
    uint32_t m_block;
    float m_baseDamageMin;
    float m_baseDamageMax;
    float m_damageMin[NUM_DAMAGES];
    float m_damageMax[NUM_DAMAGES];
    uint32_t m_statsCount;
    uint32_t m_statType[NUM_STATS];
    int32_t m_statValue[NUM_STATS];
    int32_t m_resist[NUM_SCHOOLS];
};

struct SelectedStat {
    uint32_t m_type;
    float m_value;
    float m_legendaryMod;
};

class Replay {
    public:
    Replay(const GenConfig& config, const GenSeeds& seeds, const ItemStats_C* stats, RollBias bias)
        : m_config(config), m_seeds(seeds), m_bias(bias) {
        Work& w = this->m_work;
        w.m_class = stats->m_class;
        w.m_subClass = stats->m_subClass;
        w.m_inventoryType = stats->m_inventoryType;
        w.m_quality = stats->m_quality;
        w.m_itemLevel = stats->m_itemLevel;
        w.m_delay = static_cast<uint32_t>(stats->m_delay);
        w.m_baseArmor = stats->m_resistances[0];
        w.m_armor = stats->m_resistances[0];
        w.m_block = stats->m_block;
        w.m_baseDamageMin = stats->m_damageMin[0];
        w.m_baseDamageMax = stats->m_damageMax[0];

        for (uint32_t i = 0; i < NUM_DAMAGES; i++) {
            w.m_damageMin[i] = stats->m_damageMin[i];
            w.m_damageMax[i] = stats->m_damageMax[i];
        }

        w.m_statsCount = 0;

        for (uint32_t i = 0; i < NUM_STATS; i++) {
            w.m_statType[i] = 0;
            w.m_statValue[i] = 0;
        }

        for (uint32_t i = 0; i < NUM_SCHOOLS; i++) {
            w.m_resist[i] = static_cast<int32_t>(stats->m_resistances[i]);
        }

        auto unique = config.m_uniques.find(seeds.m_uniqueId);
        this->m_unique = seeds.m_uniqueId && unique != config.m_uniques.end() ? &unique->second : nullptr;

        auto legendary = config.m_legendaries.find(seeds.m_legendaryId);
        this->m_legendary = legendary != config.m_legendaries.end() ? &legendary->second : nullptr;

        this->m_hone = (100.0f + static_cast<float>(seeds.m_honeLevel)) / 100.0f;

        if (this->m_unique && (this->m_unique->m_flags & UNIQUE_FLAG_NO_HONE)) {
            this->m_hone = 1.0f;
        }
    }

    bool Run() {
        if (this->m_seeds.m_uniqueId) {
            if (!this->m_unique) {
                return false;
            }

            this->BuildUnique();
        } else {
            this->BaseStats();
        }

        this->ItemStats();
        return true;
    }

    Work m_work;

    private:
    const GenGroup* GetGroup(int32_t id) const {
        auto it = this->m_config.m_groups.find(id);
        return it != this->m_config.m_groups.end() ? &it->second : nullptr;
    }

    uint32_t GroupMask(int32_t id) const {
        const GenGroup* group = this->GetGroup(id);
        return group ? group->m_mask : 0;
    }

    bool GroupHasFlag(int32_t id, uint32_t flag) const {
        const GenGroup* group = this->GetGroup(id);
        return group && (group->m_flags & flag);
    }

    bool IsCasterWeapon() const {
        int32_t statGroup = this->m_seeds.m_statGroup;

        if (!(this->GroupMask(statGroup) & MASK_CASTER)) {
            return false;
        }

        if (!this->GroupHasFlag(statGroup, GROUP_FLAG_RANDOM_CASTER)) {
            return true;
        }

        return Rng(this->m_seeds.m_damageSeed, STREAM_CASTER_PICK, ROLL_BIAS_NONE).Roll(50);
    }

    static float Find(const std::unordered_map<uint32_t, float>& map, uint32_t key, float fallback) {
        auto it = map.find(key);
        return it != map.end() ? it->second : fallback;
    }

    float StatRate(uint32_t stat) const {
        return Find(this->m_config.m_statRates, stat, 1.0f);
    }

    float StatLowLevelBoost(uint32_t stat) const {
        return Find(this->m_config.m_statLowLevelBoosts, stat, 0.0f);
    }

    float QualityMod(uint32_t quality) const {
        return Find(this->m_config.m_qualityMods, quality, 1.0f);
    }

    float SlotMod(uint32_t inventoryType) const {
        return Find(this->m_config.m_slotMods, inventoryType, 1.0f);
    }

    float QualityStatMod(uint32_t quality) const {
        return quality < this->m_config.m_qualityStatMods.size() ? this->m_config.m_qualityStatMods[quality] : 1.0f;
    }

    uint32_t PrimaryStatSlots(uint32_t quality) const {
        auto it = this->m_config.m_statSlots.find(quality);
        return it != this->m_config.m_statSlots.end() ? it->second.m_primary : 1;
    }

    uint32_t SecondaryStatSlots(uint32_t quality) const {
        auto it = this->m_config.m_statSlots.find(quality);
        return it != this->m_config.m_statSlots.end() ? it->second.m_secondary : 0;
    }

    float LowLevelBoostMod(float pool, float weight) const {
        float refLevel = static_cast<float>(this->m_config.m_softMaxItemLevel);

        if (weight <= 0.0f || pool <= 0.0f || pool >= refLevel) {
            return 1.0f;
        }

        float gap = 1.0f - pool / refLevel;
        float boosted = pool + this->m_config.m_lowLevelBoost * weight * gap * gap;
        return boosted / pool;
    }

    static float ArmorGroupMod(const GenGroup* group, uint32_t subClass) {
        if (!group || subClass < ITEM_SUBCLASS_ARMOR_Cloth || subClass > ITEM_SUBCLASS_ARMOR_Plate) {
            return 1.0f;
        }

        return group->m_armorMods[subClass - ITEM_SUBCLASS_ARMOR_Cloth];
    }

    static float TypeSlotArmorMod(uint32_t subClass, uint32_t inventoryType) {
        switch (subClass) {
            case ITEM_SUBCLASS_ARMOR_Cloth:
                switch (inventoryType) {
                    case INVTYPE_HEAD: return 1.05f;
                    case INVTYPE_SHOULDERS: return 0.97f;
                    case INVTYPE_CHEST: return 1.28f;
                    case INVTYPE_WAIST: return 0.73f;
                    case INVTYPE_LEGS: return 1.13f;
                    case INVTYPE_FEET: return 0.9f;
                    case INVTYPE_WRISTS: return 0.56f;
                    case INVTYPE_HANDS: return 0.80f;
                    case INVTYPE_CLOAK: return 0.66f;
                    default: return 1.0f;
                }
            case ITEM_SUBCLASS_ARMOR_Leather:
                switch (inventoryType) {
                    case INVTYPE_HEAD: return 1.7f;
                    case INVTYPE_SHOULDERS: return 1.6f;
                    case INVTYPE_CHEST: return 2.1f;
                    case INVTYPE_WAIST: return 1.56f;
                    case INVTYPE_LEGS: return 1.85f;
                    case INVTYPE_FEET: return 1.45f;
                    case INVTYPE_WRISTS: return 0.93f;
                    case INVTYPE_HANDS: return 1.33f;
                    default: return 1.0f;
                }
            case ITEM_SUBCLASS_ARMOR_Mail:
                switch (inventoryType) {
                    case INVTYPE_HEAD: return 3.26f;
                    case INVTYPE_SHOULDERS: return 3.0f;
                    case INVTYPE_CHEST: return 4.0f;
                    case INVTYPE_WAIST: return 2.25f;
                    case INVTYPE_LEGS: return 3.51f;
                    case INVTYPE_FEET: return 2.76f;
                    case INVTYPE_WRISTS: return 1.76f;
                    case INVTYPE_HANDS: return 2.5f;
                    default: return 1.0f;
                }
            case ITEM_SUBCLASS_ARMOR_Plate:
                switch (inventoryType) {
                    case INVTYPE_HEAD: return 4.04f;
                    case INVTYPE_SHOULDERS: return 3.96f;
                    case INVTYPE_CHEST: return 6.36f;
                    case INVTYPE_WAIST: return 2.8f;
                    case INVTYPE_LEGS: return 4.94f;
                    case INVTYPE_FEET: return 3.41f;
                    case INVTYPE_WRISTS: return 2.175f;
                    case INVTYPE_HANDS: return 3.12f;
                    default: return 1.0f;
                }
            case ITEM_SUBCLASS_ARMOR_SHIELD:
                return 9.1f;
            default:
                return 1.0f;
        }
    }

    static const WeaponProfile* GetWeaponProfile(uint32_t subClass) {
        for (const WeaponProfile& profile : s_weaponProfiles) {
            if (profile.m_subClass == subClass) {
                return &profile;
            }
        }

        return nullptr;
    }

    static bool IsStatPct(uint32_t stat) {
        uint8_t truncated = static_cast<uint8_t>(stat);
        return truncated >= STAT_CRIT_DAMAGE && truncated <= STAT_PCT_RED_MAGIC;
    }

    static bool GetStatCap(uint32_t stat, StatCap& cap) {
        switch (stat) {
            case STAT_MOVEMENT_SPEED:
                cap = { 1.0f, 20.0f, true, 35.0f };
                return true;
            case STAT_POTION_EFFECT:
                cap = { 1.0f, 24.0f, true, 0.0f };
                return true;
            case STAT_ADDITIONAL_SOCKET:
                cap = { 1.0f, 1.0f, false, 0.0f };
                return true;
            default:
                break;
        }

        if (stat >= STAT_MAX) {
            return false;
        }

        if (IsStatPct(stat)) {
            cap = { 1.0f, 6.0f, true, 0.0f };
            return true;
        }

        return false;
    }

    static float ApplyStatCap(uint32_t stat, float value, float legendaryMod) {
        StatCap cap;

        if (!GetStatCap(stat, cap)) {
            return value;
        }

        float maxValue = cap.m_max;

        if (cap.m_legendaryScales && legendaryMod > 1.0f) {
            maxValue = std::floor(cap.m_max * legendaryMod);
        }

        if (cap.m_hardMax > 0.0f) {
            maxValue = std::min(maxValue, cap.m_hardMax);
        }

        return std::clamp(value, cap.m_min, maxValue);
    }

    float ItemLevelNorm() const {
        float hardMax = static_cast<float>(this->m_config.m_hardMaxItemLevel);
        return std::clamp((static_cast<float>(this->m_work.m_itemLevel) - 20.0f) / (hardMax - 20.0f), 0.0f, 1.0f);
    }

    float ItemLevelNormUnsigned() const {
        return std::clamp((static_cast<float>(this->m_work.m_itemLevel) - 20.0f) / static_cast<float>(this->m_config.m_hardMaxItemLevel - 20), 0.0f, 1.0f);
    }

    float SpecialStatScaling(uint32_t stat, int32_t statGroupId, float value, uint32_t statIndex, float legendaryMod) const {
        const Work& w = this->m_work;
        uint32_t seed = this->m_seeds.m_statValueSeed;
        uint32_t base = Rng::Mix32(STREAM_STAT_SPECIAL, statIndex);
        float newValue = value;

        if (stat == STAT_STAMINA) {
            if (const GenGroup* group = this->GetGroup(statGroupId)) {
                newValue *= group->m_staminaMod;
            }
        }

        if (IsStatPct(stat)) {
            float qualityNorm = this->QualityMod(w.m_quality);
            float roll = Rng(seed, Rng::Mix32(base, 1), this->m_bias).RollFloat(0.85f, 1.15f);
            newValue = std::floor((this->ItemLevelNorm() * 4.0f + 1.0f) * qualityNorm * roll * legendaryMod * this->m_hone);
        }

        if (stat == STAT_LEECH || stat == STAT_MANA_LEECH) {
            float qualityNorm = this->QualityMod(w.m_quality);
            float roll = Rng(seed, Rng::Mix32(base, 4), this->m_bias).RollFloat(0.85f, 1.15f);
            newValue = std::floor((this->ItemLevelNorm() * 4.0f + 1.0f) * qualityNorm * roll * legendaryMod * this->m_hone * 10.0f);
        }

        if (stat == STAT_WEP_DMG_PCT && w.m_class == ITEM_CLASS_WEAPON && w.m_inventoryType != INVTYPE_2HWEAPON) {
            newValue *= 2.0f;
        }

        if (stat == STAT_ADDITIONAL_SOCKET) {
            newValue = 1;
        }

        if (stat == STAT_MOVEMENT_SPEED) {
            float qualityNorm = this->QualityMod(w.m_quality);
            float curve = std::pow(this->ItemLevelNormUnsigned(), 1.35f) * 18.0f + 1.0f;
            float variance = Rng(seed, Rng::Mix32(base, 2), this->m_bias).RollFloat(0.80f, 1.25f);
            newValue = std::floor(curve * qualityNorm * variance * this->m_hone);
        }

        if (stat == STAT_POTION_EFFECT) {
            float qualityNorm = this->QualityMod(w.m_quality);
            float curve = std::pow(this->ItemLevelNormUnsigned(), 1.85f) * 14.5f + 4.0f;
            float variance = Rng(seed, Rng::Mix32(base, 3), this->m_bias).RollFloat(0.75f, 1.30f);
            newValue = std::floor(curve * qualityNorm * variance * this->m_hone);
        }

        return ApplyStatCap(stat, newValue, legendaryMod);
    }

    void Damage(const WeaponProfile* profile) {
        Work& w = this->m_work;
        Rng rng(this->m_seeds.m_damageSeed, STREAM_DAMAGE, this->m_bias);

        float base = profile->m_coefficient * static_cast<float>(w.m_itemLevel) * (static_cast<float>(w.m_delay) / 1000.0f);
        float min = base * (rng.RollUInt(profile->m_minPctLow, profile->m_minPctHigh) / 100.0f);
        float max = base * (rng.RollUInt(profile->m_maxPctLow, profile->m_maxPctHigh) / 100.0f);

        if (this->IsCasterWeapon()) {
            min /= 1.5f;
            max /= 1.5f;
        }

        float damageBonus = (((w.m_quality - 2.0f) / 10.0f) / 2.0f) + 1.0f;
        min *= damageBonus * this->m_hone;
        max *= damageBonus * this->m_hone;

        w.m_baseDamageMin = min;
        w.m_baseDamageMax = max;
        w.m_damageMin[0] = min;
        w.m_damageMax[0] = max;
    }

    void BaseStats() {
        Work& w = this->m_work;
        Rng rng(this->m_seeds.m_statSeed, STREAM_BASE_STATS, this->m_bias);
        uint32_t ilevel = w.m_itemLevel;

        if (w.m_class == ITEM_CLASS_ARMOR && w.m_subClass != ITEM_SUBCLASS_ARMOR_Miscellaneous) {
            float armorValue = static_cast<float>(ilevel);
            armorValue *= this->LowLevelBoostMod(static_cast<float>(ilevel), 1.0f);
            armorValue *= TypeSlotArmorMod(w.m_subClass, w.m_inventoryType);
            armorValue *= this->QualityStatMod(w.m_quality);
            armorValue *= rng.RollFloat(0.9f, 1.1f);
            armorValue *= this->m_hone;
            w.m_baseArmor = static_cast<uint32_t>(armorValue);
            w.m_armor = w.m_baseArmor;
        }

        if (w.m_class == ITEM_CLASS_ARMOR && w.m_subClass == ITEM_SUBCLASS_ARMOR_SHIELD) {
            float blockValue = static_cast<float>(ilevel) * 1.5f * rng.RollFloat(0.95f, 1.05f);
            blockValue *= this->LowLevelBoostMod(static_cast<float>(ilevel), 1.0f);
            blockValue *= 1.0f + 0.125f * (w.m_quality - 2.0f);
            blockValue *= this->m_hone;
            w.m_block = static_cast<uint32_t>(blockValue);
        }

        if (w.m_class == ITEM_CLASS_WEAPON) {
            if (const WeaponProfile* profile = GetWeaponProfile(w.m_subClass)) {
                this->Damage(profile);
            }
        }
    }

    void BuildUnique() {
        Work& w = this->m_work;
        const GenUnique& unique = *this->m_unique;
        uint32_t ilevel = w.m_itemLevel;

        w.m_baseArmor = 0;

        if (unique.m_armorMin >= 0) {
            Rng rng(this->m_seeds.m_statSeed, STREAM_UNIQUE_ARMOR, this->m_bias);
            float armorValue = static_cast<float>(rng.RollInt(unique.m_armorMin, unique.m_armorMax));
            w.m_baseArmor = static_cast<uint32_t>(armorValue * this->m_hone);
        } else if (w.m_class == ITEM_CLASS_ARMOR && w.m_subClass != ITEM_SUBCLASS_ARMOR_Miscellaneous && w.m_inventoryType != INVTYPE_RELIC) {
            float armorValue = static_cast<float>(ilevel);
            armorValue *= this->LowLevelBoostMod(static_cast<float>(ilevel), 1.0f);
            armorValue *= TypeSlotArmorMod(w.m_subClass, w.m_inventoryType);
            armorValue *= this->QualityStatMod(w.m_quality);
            armorValue *= this->m_hone;
            w.m_baseArmor = static_cast<uint32_t>(armorValue);
        }

        w.m_armor = w.m_baseArmor;
        w.m_block = 0;

        if (unique.m_blockMin >= 0) {
            Rng rng(this->m_seeds.m_statSeed, STREAM_UNIQUE_BLOCK, this->m_bias);
            float blockValue = static_cast<float>(rng.RollInt(unique.m_blockMin, unique.m_blockMax));
            w.m_block = static_cast<uint32_t>(blockValue * this->m_hone);
        } else if (w.m_class == ITEM_CLASS_ARMOR && w.m_subClass == ITEM_SUBCLASS_ARMOR_SHIELD) {
            float blockValue = static_cast<float>(ilevel) * 1.5f;
            blockValue *= this->LowLevelBoostMod(static_cast<float>(ilevel), 1.0f);
            blockValue *= 1.0f + 0.125f * (static_cast<float>(w.m_quality) - 2.0f);
            blockValue *= this->m_hone;
            w.m_block = static_cast<uint32_t>(blockValue);
        }

        w.m_baseDamageMin = 0.0f;
        w.m_baseDamageMax = 0.0f;

        for (uint32_t i = 0; i < NUM_DAMAGES; i++) {
            w.m_damageMin[i] = 0.0f;
            w.m_damageMax[i] = 0.0f;
        }

        if (w.m_class != ITEM_CLASS_WEAPON) {
            return;
        }

        const WeaponProfile* profile = GetWeaponProfile(w.m_subClass);

        if (unique.m_dmgMinLow >= 0.0f) {
            Rng rng(this->m_seeds.m_damageSeed, STREAM_UNIQUE_DAMAGE, this->m_bias);
            w.m_baseDamageMin = rng.RollFloat(unique.m_dmgMinLow, unique.m_dmgMinHigh) * this->m_hone;
            w.m_baseDamageMax = rng.RollFloat(unique.m_dmgMaxLow, unique.m_dmgMaxHigh) * this->m_hone;
        } else if (profile && w.m_delay) {
            float base = profile->m_coefficient * static_cast<float>(ilevel) * (static_cast<float>(w.m_delay) / 1000.0f);
            Rng rng(this->m_seeds.m_damageSeed, STREAM_UNIQUE_DAMAGE, this->m_bias);
            w.m_baseDamageMin = base * (rng.RollUInt(profile->m_minPctLow, profile->m_minPctHigh) / 100.0f) * this->m_hone;
            w.m_baseDamageMax = base * (rng.RollUInt(profile->m_maxPctLow, profile->m_maxPctHigh) / 100.0f) * this->m_hone;
        }

        if (w.m_baseDamageMin > w.m_baseDamageMax) {
            std::swap(w.m_baseDamageMin, w.m_baseDamageMax);
        }

        w.m_damageMin[0] = w.m_baseDamageMin;
        w.m_damageMax[0] = w.m_baseDamageMax;

        if (unique.m_dmg2MinLow >= 0.0f) {
            Rng rng(this->m_seeds.m_damageSeed, STREAM_UNIQUE_DAMAGE2, this->m_bias);
            float min = rng.RollFloat(unique.m_dmg2MinLow, unique.m_dmg2MinHigh) * this->m_hone;
            float max = rng.RollFloat(unique.m_dmg2MaxLow, unique.m_dmg2MaxHigh) * this->m_hone;

            if (min > max) {
                std::swap(min, max);
            }

            w.m_damageMin[1] = min;
            w.m_damageMax[1] = max;
        }
    }

    int32_t TrinketGroup(int32_t statGroup) const {
        const GenGroup* group = this->GetGroup(statGroup);

        if (!group || group->m_trinketGroup < 0 || !this->GetGroup(group->m_trinketGroup)) {
            return statGroup;
        }

        return group->m_trinketGroup;
    }

    std::vector<uint32_t> TertiaryStats() const {
        const Work& w = this->m_work;
        std::vector<uint32_t> tertiary;
        uint32_t groupMask = this->GroupMask(this->m_seeds.m_statGroup);
        bool armor = w.m_class == ITEM_CLASS_ARMOR;
        uint32_t inv = w.m_inventoryType;

        if (armor && (inv == INVTYPE_NECK || inv == INVTYPE_FINGER)) {
            tertiary.push_back(STAT_MAGIC_FIND);
        }

        if (w.m_class == ITEM_CLASS_WEAPON) {
            tertiary.push_back(STAT_WEP_DMG_PCT);
        }

        if (armor && inv != INVTYPE_NECK && inv != INVTYPE_FINGER && inv != INVTYPE_TRINKET && inv != INVTYPE_RELIC) {
            tertiary.push_back(STAT_ARMOR_PCT);
        }

        if (armor && inv == INVTYPE_TRINKET) {
            tertiary.push_back(STAT_RANDOM_RESIST);
        }

        if (armor && inv == INVTYPE_HANDS) {
            Rng leechRng(this->m_seeds.m_statValueSeed, STREAM_TERTIARY, ROLL_BIAS_NONE);
            tertiary.push_back(leechRng.Roll(50) ? STAT_MANA_LEECH : STAT_LEECH);
        }

        if (armor && inv == INVTYPE_FINGER) {
            if (groupMask & MASK_STR) {
                tertiary.push_back(STAT_PCT_STR);
            }

            if (groupMask & MASK_AGI) {
                tertiary.push_back(STAT_PCT_AGI);
            }

            if (groupMask & MASK_INT) {
                tertiary.push_back(STAT_PCT_INT);
            }

            if (groupMask & MASK_SPI) {
                tertiary.push_back(STAT_PCT_SPI);
            }
        }

        if (armor && inv == INVTYPE_HEAD) {
            if (groupMask & MASK_DPS) {
                tertiary.push_back(STAT_CRIT_DAMAGE);
            }

            if (groupMask & MASK_HEALING) {
                tertiary.push_back(STAT_CRIT_HEALING);
            }

            if (groupMask & MASK_TANK) {
                tertiary.push_back(STAT_PCT_RED_PHYS);
            }
        }

        if (armor && inv == INVTYPE_NECK) {
            if ((groupMask & MASK_STR_DPS) || (groupMask & MASK_AGI_DPS)) {
                tertiary.push_back(STAT_PCT_ATK_POWER);
            }

            if (groupMask & MASK_HEALING) {
                tertiary.push_back(STAT_PCT_HEALING);
            }

            if ((groupMask & MASK_INT_DPS) || (groupMask & MASK_SPI_DPS)) {
                tertiary.push_back(STAT_PCT_SPELL_DMG);
            }

            if (groupMask & MASK_TANK) {
                tertiary.push_back(STAT_PCT_RED_MAGIC);
            }
        }

        if (armor && inv == INVTYPE_FEET) {
            tertiary.push_back(STAT_MOVEMENT_SPEED);
        }

        if (armor && inv == INVTYPE_WAIST) {
            tertiary.push_back(STAT_POTION_EFFECT);
        }

        return tertiary;
    }

    float ScaleStat(float points, uint32_t type, float boostPool, float tierMod) const {
        points *= this->StatRate(type);
        points *= this->LowLevelBoostMod(boostPool, this->StatLowLevelBoost(type));
        points *= this->QualityMod(this->m_work.m_quality);
        points *= this->SlotMod(this->m_work.m_inventoryType);
        points *= tierMod;
        return points;
    }

    void ItemStats() {
        Work& w = this->m_work;
        uint32_t seed = this->m_seeds.m_statValueSeed;
        Rng layoutRng(seed, STREAM_STAT_LAYOUT, ROLL_BIAS_NONE);
        const GenUnique* unique = this->m_unique;
        const GenLegendary* leg = this->m_legendary;
        int32_t statGroupId = this->m_seeds.m_statGroup;
        bool isTrinket = w.m_class == ITEM_CLASS_ARMOR && w.m_inventoryType == INVTYPE_TRINKET;

        if (isTrinket && !unique && (!leg || leg->m_statGroupOverride == -1)) {
            statGroupId = this->TrinketGroup(this->m_seeds.m_statGroup);
        }

        std::vector<SelectedStat> selected;
        std::vector<uint32_t> primary;
        std::vector<uint32_t> secondary;

        if (const GenGroup* group = this->GetGroup(statGroupId)) {
            primary = group->m_primaryStats;
            secondary = group->m_secondaryStats;
        }

        std::vector<uint32_t> tertiary = this->TertiaryStats();
        secondary.insert(secondary.end(), tertiary.begin(), tertiary.end());
        layoutRng.Shuffle(primary);
        layoutRng.Shuffle(secondary);

        float pool = static_cast<float>(w.m_itemLevel);
        float boostPool = pool;
        uint32_t primarySlots = this->PrimaryStatSlots(w.m_quality);
        uint32_t secondarySlots = this->SecondaryStatSlots(w.m_quality);

        if (isTrinket) {
            primarySlots = 1;
            secondarySlots = (w.m_quality >= QUALITY_UNCOMMON ? 1 : 0) + (w.m_quality >= QUALITY_RARE ? 1 : 0);
        }

        if (leg) {
            if (leg->m_primaryStatCountMod != 0) {
                primarySlots = static_cast<uint32_t>(static_cast<int32_t>(leg->m_primaryStatCountMod));
            }

            if (leg->m_secondaryStatCountMod != 0) {
                secondarySlots = static_cast<uint32_t>(static_cast<int32_t>(leg->m_secondaryStatCountMod));
            }
        }

        primarySlots = primarySlots > primary.size() ? static_cast<uint32_t>(primary.size()) : primarySlots;
        secondarySlots = secondarySlots > secondary.size() ? static_cast<uint32_t>(secondary.size()) : secondarySlots;

        if (this->GroupHasFlag(statGroupId, GROUP_FLAG_TWO_PRIMARIES)) {
            primarySlots = std::min<uint32_t>(primarySlots, 2);
        }

        if (unique) {
            primarySlots = 0;
            secondarySlots = 0;
        }

        const std::vector<uint32_t>& additional = this->m_seeds.m_additionalStats;
        float allStatMod = 1.0f;

        if (primarySlots > 0 || secondarySlots > 0 || !additional.empty() || unique) {
            pool *= this->m_config.m_poolMod;

            if (w.m_class == ITEM_CLASS_ARMOR) {
                if (const GenGroup* group = this->GetGroup(this->m_seeds.m_statGroup)) {
                    pool *= ArmorGroupMod(group, w.m_subClass);
                }
            }

            float lowBound = pool * this->m_config.m_lowBound;
            float highBound = pool * this->m_config.m_highBound;
            float legPrimaryMod = leg ? leg->m_primaryStatModifier : 1.0f;
            float legSecondaryMod = leg ? leg->m_secondaryStatModifier : 1.0f;

            if (unique) {
                for (const GenUniqueStat& stat : unique->m_stats) {
                    Rng statRng(seed, Rng::Mix32(STREAM_UNIQUE_STAT, stat.m_idx), this->m_bias);
                    float value = static_cast<float>(statRng.RollInt(stat.m_min, stat.m_max));
                    value *= this->m_hone;

                    if (stat.m_type == STAT_PCT_ALL_STAT) {
                        allStatMod += (value / 100.0f);
                    }

                    selected.push_back({ stat.m_type, value, 1.0f });
                }
            }

            for (uint32_t i = 0; i < primarySlots; i++) {
                float primaryStatMod = legPrimaryMod;
                primaryStatMod *= this->m_hone;

                Rng statRng(seed, Rng::Mix32(STREAM_STAT_ROLL, i), this->m_bias);
                float statPoints = statRng.RollFloat(lowBound, highBound);
                statPoints *= primaryStatMod;
                statPoints = this->ScaleStat(statPoints, primary[i], boostPool, this->m_config.m_primaryMod);
                statPoints = this->SpecialStatScaling(primary[i], statGroupId, statPoints, i, legPrimaryMod);
                selected.push_back({ primary[i], statPoints, legPrimaryMod });
            }

            for (uint32_t i = 0; i < secondarySlots; i++) {
                float secondaryStatMod = legSecondaryMod;
                secondaryStatMod *= this->m_hone;

                Rng statRng(seed, Rng::Mix32(STREAM_STAT_ROLL, 0x8000u | i), this->m_bias);
                float statPoints = statRng.RollFloat(lowBound, highBound);
                statPoints *= secondaryStatMod;
                statPoints = this->ScaleStat(statPoints, secondary[i], boostPool, this->m_config.m_secondaryMod);
                statPoints = this->SpecialStatScaling(secondary[i], statGroupId, statPoints, 0x8000u | i, legSecondaryMod);

                if (secondary[i] == STAT_PCT_ALL_STAT) {
                    allStatMod += (statPoints / 100.0f);
                }

                selected.push_back({ secondary[i], statPoints, legSecondaryMod });
            }

            if (!additional.empty() && (!unique || !(unique->m_flags & UNIQUE_FLAG_NO_ADDITIONAL_STATS))) {
                std::vector<uint32_t> additionalPool;

                if (const GenGroup* group = this->GetGroup(STAT_GROUP_ADDITIONAL_STAT)) {
                    additionalPool = group->m_secondaryStats;
                }

                std::vector<uint32_t> extra = this->TertiaryStats();
                additionalPool.insert(additionalPool.end(), extra.begin(), extra.end());

                for (uint32_t i = 0; i < additional.size(); i++) {
                    uint32_t statType;

                    if (additional[i] == ADDITIONAL_STAT_FOLLOW_GROUP) {
                        std::vector<uint32_t> candidates;

                        for (uint32_t candidate : additionalPool) {
                            bool used = false;

                            for (const SelectedStat& s : selected) {
                                if (s.m_type == candidate) {
                                    used = true;
                                    break;
                                }
                            }

                            if (!used) {
                                candidates.push_back(candidate);
                            }
                        }

                        if (candidates.empty()) {
                            continue;
                        }

                        Rng pickRng(seed, Rng::Mix32(STREAM_ADDITIONAL_STAT, 0x8000u | i), ROLL_BIAS_NONE);
                        statType = candidates[pickRng.NextUInt(0, static_cast<uint32_t>(candidates.size()) - 1)];
                    } else {
                        statType = additional[i];
                    }

                    float statMod = legSecondaryMod;
                    statMod *= this->m_hone;

                    float statPoints = (lowBound + highBound) / 2.0f;
                    statPoints *= statMod;
                    statPoints = this->ScaleStat(statPoints, statType, boostPool, this->m_config.m_secondaryMod);
                    statPoints = this->SpecialStatScaling(statType, statGroupId, statPoints, 0xC000u | i, legSecondaryMod);

                    if (statType == STAT_PCT_ALL_STAT) {
                        allStatMod += (statPoints / 100.0f);
                    }

                    selected.push_back({ statType, statPoints, legSecondaryMod });
                }
            }
        }

        if (!unique && w.m_class == ITEM_CLASS_WEAPON && this->IsCasterWeapon() && w.m_inventoryType != INVTYPE_RANGED && w.m_inventoryType != INVTYPE_RANGEDRIGHT) {
            float avgDamage = (w.m_baseDamageMin + w.m_baseDamageMax) / 2.0f;
            float dps = avgDamage / (w.m_delay / 1000.0f);
            float lostDPS = dps * 0.5f;
            float spellPowerVal = lostDPS * 5.0f;

            if (w.m_inventoryType == INVTYPE_2HWEAPON) {
                spellPowerVal *= 1.5f;
            }

            bool addSp = true;

            for (SelectedStat& s : selected) {
                if (s.m_type == STAT_SPELL_POWER) {
                    addSp = false;
                    s.m_value = spellPowerVal;
                }
            }

            if (addSp) {
                selected.push_back({ STAT_SPELL_POWER, spellPowerVal, 1.0f });
            }
        }

        uint32_t setStats = 0;

        for (uint32_t i = 0; i < selected.size(); i++) {
            uint32_t type = selected[i].m_type;

            if (type == STAT_RANDOM_RESIST) {
                Rng resistRng(seed, Rng::Mix32(STREAM_RESIST_PICK, i), ROLL_BIAS_NONE);
                type = resistRng.NextUInt(STAT_FIRE_RESIST, STAT_ARCANE_RESIST);
            }

            float scaled = selected[i].m_value * allStatMod;

            if (unique) {
                StatCap cap;

                if (!(unique->m_flags & UNIQUE_FLAG_IGNORE_STAT_CAPS) && GetStatCap(type, cap) && cap.m_hardMax > 0.0f) {
                    scaled = std::min(scaled, cap.m_hardMax);
                }
            } else {
                scaled = ApplyStatCap(type, scaled, selected[i].m_legendaryMod);
            }

            int32_t value = static_cast<int32_t>(std::ceil(scaled));

            if (type >= STAT_HOLY_RESIST && type <= STAT_ARCANE_RESIST) {
                w.m_resist[type - STAT_HOLY_RESIST + 1] = value;
            } else if (setStats < NUM_STATS) {
                w.m_statType[setStats] = type;
                w.m_statValue[setStats] = value;
                setStats++;
            }
        }

        w.m_statsCount = setStats;

        int32_t armorPct = 0;
        int32_t wepDmgPct = 0;

        for (uint32_t i = 0; i < w.m_statsCount; i++) {
            if (w.m_statType[i] == STAT_ARMOR_PCT) {
                armorPct += w.m_statValue[i];
            } else if (w.m_statType[i] == STAT_WEP_DMG_PCT) {
                wepDmgPct += w.m_statValue[i];
            }
        }

        w.m_armor = static_cast<uint32_t>(std::max(0.0f, w.m_baseArmor * (1.0f + (armorPct / 100.0f))));

        float dmgFactor = 1.0f + (wepDmgPct / 100.0f);
        w.m_damageMin[0] = std::max(0.0f, w.m_baseDamageMin * dmgFactor);
        w.m_damageMax[0] = std::max(0.0f, w.m_baseDamageMax * dmgFactor);
    }

    const GenConfig& m_config;
    const GenSeeds& m_seeds;
    RollBias m_bias;
    const GenUnique* m_unique;
    const GenLegendary* m_legendary;
    float m_hone;
};

static Range MakeRange(int32_t a, int32_t b, int32_t live, int32_t unhoned) {
    return { std::min(a, b), std::max(a, b), std::max(0, live - unhoned) };
}

static bool Near(float a, float b) {
    return std::fabs(a - b) < 0.01f;
}

bool ComputeRanges(const GenConfig& config, const GenSeeds& seeds, const ItemStats_C* stats, Ranges& out) {
    out = {};

    if (!config.m_loaded || !stats) {
        return false;
    }

    GenSeeds baseSeeds = seeds;
    baseSeeds.m_honeLevel = 0;

    Replay natural(config, seeds, stats, ROLL_BIAS_NONE);
    Replay low(config, baseSeeds, stats, ROLL_BIAS_LOW);
    Replay high(config, baseSeeds, stats, ROLL_BIAS_HIGH);
    Replay unhoned(config, baseSeeds, stats, ROLL_BIAS_NONE);
    bool honed = seeds.m_honeLevel > 0;

    if (!natural.Run() || !low.Run() || !high.Run() || (honed && !unhoned.Run())) {
        return false;
    }

    const Work& n = natural.m_work;
    const Work& l = low.m_work;
    const Work& h = high.m_work;
    const Work& u = honed ? unhoned.m_work : natural.m_work;

    if (n.m_armor == stats->m_resistances[0] && l.m_armor != h.m_armor) {
        out.m_hasArmor = true;
        out.m_armor = MakeRange(static_cast<int32_t>(l.m_armor), static_cast<int32_t>(h.m_armor), static_cast<int32_t>(n.m_armor), static_cast<int32_t>(u.m_armor));
    }

    if (n.m_block == stats->m_block && l.m_block != h.m_block) {
        out.m_hasBlock = true;
        out.m_block = MakeRange(static_cast<int32_t>(l.m_block), static_cast<int32_t>(h.m_block), static_cast<int32_t>(n.m_block), static_cast<int32_t>(u.m_block));
    }

    for (uint32_t d = 0; d < NUM_DAMAGES; d++) {
        bool matches = Near(n.m_damageMin[d], stats->m_damageMin[d]) && Near(n.m_damageMax[d], stats->m_damageMax[d]);
        bool rolled = !Near(l.m_damageMin[d], h.m_damageMin[d]) || !Near(l.m_damageMax[d], h.m_damageMax[d]);

        if (matches && rolled) {
            out.m_hasDamage[d] = true;
            out.m_damage[d] = { l.m_damageMin[d], l.m_damageMax[d], h.m_damageMin[d], h.m_damageMax[d], u.m_damageMin[d], u.m_damageMax[d] };
        }
    }

    uint32_t liveCount = stats->m_statsCount > 0 ? static_cast<uint32_t>(stats->m_statsCount) : 0;

    for (uint32_t i = 0; i < liveCount && i < NUM_STATS && i < n.m_statsCount; i++) {
        uint32_t type = stats->m_statType[i];
        int32_t value = static_cast<int32_t>(stats->m_statValue[i]);

        if (n.m_statType[i] != type || n.m_statValue[i] != value || l.m_statType[i] != type || h.m_statType[i] != type || l.m_statValue[i] == h.m_statValue[i]) {
            continue;
        }

        int32_t unhonedValue = i < u.m_statsCount && u.m_statType[i] == type ? u.m_statValue[i] : value;
        out.m_stats[out.m_numStats++] = { i, type, MakeRange(l.m_statValue[i], h.m_statValue[i], value, unhonedValue) };
    }

    for (uint32_t s = 1; s < NUM_SCHOOLS; s++) {
        if (n.m_resist[s] == static_cast<int32_t>(stats->m_resistances[s]) && l.m_resist[s] != h.m_resist[s]) {
            out.m_hasResist[s] = true;
            out.m_resist[s] = MakeRange(l.m_resist[s], h.m_resist[s], n.m_resist[s], u.m_resist[s]);
        }
    }

    return true;
}

}
