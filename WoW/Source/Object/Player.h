#ifndef WOW_SOURCE_OBJECT_PLAYER_H
#define WOW_SOURCE_OBJECT_PLAYER_H

#include <cstddef>
#include <cstdint>
#include "WoW/Source/Object/ObjectClient/VisibleItem_C.h"
#include "WoW/Source/Object/WGUID.h"
#include "Engine/Source/Storm/H/storm.h"
#include "WoW/Source/Magic/MagicClient/SpellEnums.h"
#include "WoW/Source/Object/Types.h"
#include "WoW/Source/Object/QuestCache.h"
#include "WoW/Source/Object/Object.h"
#include "WoW/Source/Object/Unit.h"
constexpr uint32_t MAX_HONOR_CURRENCY = 75000;
constexpr uint32_t MAX_ARENA_CURRENCY = 10000;
constexpr int32_t MAX_DAILY_QUESTS = 25;
constexpr int32_t NUM_PLAYER_SKILLS = 128;

enum COMBAT_RATING : int32_t {
    CR_WEAPON_SKILL = 0,
    CR_DEFENSE_SKILL = 1,
    CR_DODGE = 2,
    CR_PARRY = 3,
    CR_BLOCK = 4,
    CR_HIT_MELEE = 5,
    CR_HIT_RANGED = 6,
    CR_HIT_SPELL = 7,
    CR_CRIT_MELEE = 8,
    CR_CRIT_RANGED = 9,
    CR_CRIT_SPELL = 10,
    CR_HIT_TAKEN_MELEE = 11,
    CR_HIT_TAKEN_RANGED = 12,
    CR_HIT_TAKEN_SPELL = 13,
    CR_CRIT_TAKEN_MELEE = 14,
    CR_CRIT_TAKEN_RANGED = 15,
    CR_CRIT_TAKEN_SPELL = 16,
    CR_HASTE_MELEE = 17,
    CR_HASTE_RANGED = 18,
    CR_HASTE_SPELL = 19,
    CR_WEAPON_SKILL_MAINHAND = 20,
    CR_WEAPON_SKILL_OFFHAND = 21,
    CR_WEAPON_SKILL_RANGED = 22,
    CR_EXPERTISE = 23,
    CR_ARMOR_PENETRATION = 24,
    NUM_COMBAT_RATINGS = 25,
};
constexpr uint32_t MAX_ARENA_TEAMS = 3;

enum ARENA_TEAM_INFO : uint32_t {
    ARENA_TEAM_INFO_ID = 0,
    ARENA_TEAM_INFO_TYPE = 1,
    ARENA_TEAM_INFO_MEMBER = 2,
    ARENA_TEAM_INFO_GAMES_WEEK = 3,
    ARENA_TEAM_INFO_GAMES_SEASON = 4,
    ARENA_TEAM_INFO_WINS_SEASON = 5,
    ARENA_TEAM_INFO_PERSONAL_RATING = 6,
    NUM_ARENA_TEAM_INFO_FIELDS = 7,
};

class CGPlayerLocalData;

enum QUEST_LOG_ENTRY_STATE : uint32_t {
    QUEST_LOG_ENTRY_COMPLETE = 0x1,
    QUEST_LOG_ENTRY_FAILED = 0x2,
};
constexpr uint32_t QUESTLOG_FLAGS_NUM_COUNTS = 4;
constexpr uint32_t NUM_QUEST_LOG_SLOTS = 100;

struct PlayerQuestLogEntry {
    /* 0000 */ uint32_t m_questId;
    /* 0004 */ uint32_t m_state;
    /* 0008 */ uint16_t m_counts [QUESTLOG_FLAGS_NUM_COUNTS];
    /* 0010 */ uint32_t m_time;
};

struct PlayerSkillInfo {
    /* 0000 */ uint16_t m_skillId;
    /* 0002 */ uint16_t m_step;
    /* 0004 */ uint16_t m_rank;
    /* 0006 */ uint16_t m_maxRank;
    /* 0008 */ uint16_t m_tempBonus;
    /* 000A */ uint16_t m_permBonus;
};

class CGPlayer {
    public:
    PlayerQuestLogEntry* GetQuestLogEntry(uint32_t slot);
    uint32_t GetBuybackPrice(uint32_t slot);
    bool HasPvpMedal(uint32_t medal);
    bool HasAuraVision(uint8_t vision);
    static const std::array<uint32_t, 892> s_localMirrorFields;

    static uint32_t DescriptorToMirrorOffset(uint32_t offset, uint32_t size, int32_t local, uint32_t base);
    static uint32_t GetSavedIndexFromDataIndex(uint32_t index, uint32_t count, int32_t local);
    static int32_t TotalFields();
    static int32_t TotalRemoteFields();

    /* 0000 */ CGPlayerLocalData* m_player;
    /* 0004 */ void* m_playerMirror;

    float GetDrunknessTurnValue();
    int32_t HasZoneExplored(int32_t zone);
    bool IsDrunk();
};

class CGPlayerData {
    public:
    /* 0000 */ WOWGUID m_playerDuelArbiter;
    /* 0008 */ uint32_t m_playerFlags;
    /* 000C */ uint32_t m_playerGuildid;
    /* 0010 */ uint32_t m_playerGuildrank;
    /* 0014 */ uint8_t m_playerBytes [4];
    /* 0018 */ uint8_t m_playerBytes2 [4];
    /* 001C */ uint8_t m_playerBytes3 [4];
    /* 0020 */ uint32_t m_playerDuelTeam;
    /* 0024 */ uint32_t m_playerGuildTimestamp;
    /* 0028 */ PlayerQuestLogEntry m_playerQuestLog [NUM_QUEST_LOG_SLOTS];
    /* 07F8 */ VisibleItem_C m_playerVisibleItems [19];
    /* 0890 */ uint32_t m_playerChosenTitle;
    /* 0894 */ int32_t m_playerFakeInebriation;
    /* 0898 */ uint32_t m_playerFieldPad0;
    /* 089C */ uint32_t m_playerFieldPad1;
};

class CGPlayerLocalData : public CGPlayerData {
    public:
    enum LocalFlags : uint8_t {
        LOCAL_FLAG_NONE = 0,
        LOCAL_FLAG_ACTIVE_PET = 0x1,
        LOCAL_FLAG_TRACK_STEALTHED = 0x2,
        LOCAL_FLAG_UNKNOWN_2 = 0x4,
        LOCAL_FLAG_REPOP_DELAY = 0x8,
        LOCAL_FLAG_REPOP_IMMEDIATE = 0x10,
    };



    /* 08A0 */ WOWGUID m_playerFieldInvSlotHead [23];
    /* 0958 */ WOWGUID m_playerFieldPackSlot1 [16];
    /* 09D8 */ WOWGUID m_playerFieldBankSlot1 [28];
    /* 0AB8 */ WOWGUID m_playerFieldBankbagSlot1 [7];
    /* 0AF0 */ WOWGUID m_playerFieldVendorbuybackSlot1 [NUM_BUYBACK_SLOTS];
    /* 0B50 */ WOWGUID m_playerFieldKeyringSlot1 [32];
    /* 0C50 */ WOWGUID m_playerFieldCurrencytokenSlot1 [32];
    /* 0D50 */ WOWGUID m_playerFarsight;
    /* 0D58 */ uint64_t m_playerFieldKnownTitles [3];
    /* 0D70 */ WOWGUID m_playerFieldKnownCurrencies;
    /* 0D78 */ uint32_t m_playerXp;
    /* 0D7C */ uint32_t m_playerNextLevelXp;
    /* 0D80 */ PlayerSkillInfo m_playerSkillInfo [NUM_PLAYER_SKILLS];
    /* 1380 */ int32_t m_playerCharacterPoints [2];
    /* 1388 */ uint32_t m_playerTrackCreatures;
    /* 138C */ uint32_t m_playerTrackResources;
    /* 1390 */ float m_playerBlockPercentage;
    /* 1394 */ float m_playerDodgePercentage;
    /* 1398 */ float m_playerParryPercentage;
    /* 139C */ uint32_t m_playerExpertise;
    /* 13A0 */ uint32_t m_playerOffhandExpertise;
    /* 13A4 */ float m_playerCritPercentage;
    /* 13A8 */ float m_playerRangedCritPercentage;
    /* 13AC */ float m_playerOffhandCritPercentage;
    /* 13B0 */ float m_playerSpellCritPercentage1 [NUM_SPELL_SCHOOLS];
    /* 13CC */ uint32_t m_playerShieldBlock;
    /* 13D0 */ float m_playerShieldBlockCritPercentage;
    /* 13D4 */ uint8_t m_playerExploredZones1 [512];
    /* 15D4 */ uint32_t m_playerRestStateExperience;
    /* 15D8 */ uint32_t m_playerFieldCoinage;
    /* 15DC */ uint32_t m_playerFieldModDamageDonePos [NUM_SPELL_SCHOOLS];
    /* 15F8 */ uint32_t m_playerFieldModDamageDoneNeg [NUM_SPELL_SCHOOLS];
    /* 1614 */ float m_playerFieldModDamageDonePct [7];
    /* 1630 */ uint32_t m_playerFieldModHealingDonePos;
    /* 1634 */ float m_playerFieldModHealingPct;
    /* 1638 */ float m_playerFieldModHealingDonePct;
    /* 163C */ uint32_t m_playerFieldModTargetResistance;
    /* 1640 */ uint32_t m_playerFieldModTargetPhysicalResistance;
    /* 1644 */ uint8_t m_playerFieldBytes [4];
    /* 1648 */ uint32_t m_playerAmmoId;
    /* 164C */ uint32_t m_playerSelfResSpell;
    /* 1650 */ uint32_t m_playerFieldPvpMedals;
    /* 1654 */ uint32_t m_playerFieldBuybackPrice1 [NUM_BUYBACK_SLOTS];
    /* 1684 */ uint32_t m_playerFieldBuybackTimestamp1 [NUM_BUYBACK_SLOTS];
    /* 16B4 */ uint16_t m_playerFieldKills [2];
    /* 16B8 */ uint32_t m_playerFieldTodayContribution;
    /* 16BC */ uint32_t m_playerFieldYesterdayContribution;
    /* 16C0 */ uint32_t m_playerFieldLifetimeHonorbaleKills;
    /* 16C4 */ uint32_t m_playerFieldBytes2;
    /* 16C8 */ uint32_t m_playerFieldWatchedFactionIndex;
    /* 16CC */ uint32_t m_playerFieldCombatRating1 [NUM_COMBAT_RATINGS];
    /* 1730 */ uint32_t m_playerFieldArenaTeamInfo11 [MAX_ARENA_TEAMS * NUM_ARENA_TEAM_INFO_FIELDS];
    /* 1784 */ uint32_t m_playerFieldHonorCurrency;
    /* 1788 */ uint32_t m_playerFieldArenaCurrency;
    /* 178C */ uint32_t m_playerFieldMaxLevel;
    /* 1790 */ uint32_t m_playerFieldDailyQuests1 [MAX_DAILY_QUESTS];
    static constexpr int32_t NUM_RUNE_TYPES = 4;
    /* 17F4 */ float m_playerRuneRegen1 [NUM_RUNE_TYPES];
    /* 1804 */ uint32_t m_playerNoReagentCost1 [NUM_SPELL_CLASSES_MASK];
    /* 1810 */ uint32_t m_playerFieldGlyphSlots1 [6];
    /* 1828 */ uint32_t m_playerFieldGlyphs1 [6];
    /* 1840 */ uint32_t m_playerGlyphsEnabled;
    /* 1844 */ uint32_t m_playerPetSpellPower;
    // HoT: stats the server tracks beyond the stock fields.
    /* 1848 */ int32_t m_playerFieldModHealingDoneSchoolPos [NUM_SPELL_SCHOOLS];
    /* 1864 */ int32_t m_playerFieldModSpellPenetration [NUM_SPELL_SCHOOLS];
    /* 1880 */ int32_t m_playerFieldModSpellPenetrationTotal;
    /* 1884 */ int32_t m_playerFieldMagicFind;
    /* 1888 */ float m_playerFieldHealthLeech;
    /* 188C */ float m_playerFieldManaLeech;
    /* 1890 */ float m_playerFieldCritDamageMod;
    /* 1894 */ float m_playerFieldCritHealingMod;
    /* 1898 */ float m_playerFieldHealthRegen;
    /* 189C */ float m_playerFieldHealthRegenInCombat;
};

constexpr uint32_t NUM_PLAYER_REMOTE_FIELDS = sizeof(CGPlayerData) / sizeof(uint32_t);
constexpr uint32_t NUM_PLAYER_LOCAL_FIELDS = (sizeof(CGPlayerLocalData) - sizeof(CGPlayerData)) / sizeof(uint32_t);

static_assert(offsetof(CGPlayerData, m_playerVisibleItems) == (PLAYER_VISIBLE_ITEM_1_ENTRYID - UNIT_END) * sizeof(uint32_t), "update field layout");
static_assert(NUM_PLAYER_REMOTE_FIELDS == PLAYER_FIELD_INV_SLOT_HEAD - UNIT_END, "update field layout");
static_assert(NUM_PLAYER_REMOTE_FIELDS + NUM_PLAYER_LOCAL_FIELDS == PLAYER_END - UNIT_END, "update field layout");

#endif
