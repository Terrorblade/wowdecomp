#include "Player.h"
#include "WoW/Source/Object/Unit.h"
#include <algorithm>
#include <iterator>

// The remote fields from PLAYER_FLAGS up to the padding are mirrored in order.
static const uint32_t FIRST_MIRROR_FIELD = PLAYER_FLAGS - UNIT_END;
static const uint32_t NUM_MIRROR_FIELDS = PLAYER_FIELD_PAD_0 - PLAYER_FLAGS;

// STATIC: 0x00AC4E80
static constexpr bool IsUnsavedPlayerLocalField(uint32_t field) {
    switch (field) {
        case PLAYER_TRACK_CREATURES:
        case PLAYER_SELF_RES_SPELL:
        case PLAYER_FIELD_PVP_MEDALS:
        case PLAYER_FIELD_YESTERDAY_CONTRIBUTION:
        case PLAYER_FIELD_MAX_LEVEL:
            return true;

        default:
            return field >= PLAYER_SKILL_INFO_1_1 && field < PLAYER_CHARACTER_POINTS1 && (field - PLAYER_SKILL_INFO_1_1) % 3 == 0;
    }
}

static_assert(CountMirrorFields(PLAYER_FIELD_INV_SLOT_HEAD, PLAYER_END, IsUnsavedPlayerLocalField) == 892, "player local mirror fields");
const std::array<uint32_t, 892> CGPlayer::s_localMirrorFields = BuildMirrorFieldList<892>(PLAYER_FIELD_INV_SLOT_HEAD, PLAYER_FIELD_INV_SLOT_HEAD, PLAYER_END, IsUnsavedPlayerLocalField);

// VERIFY: e6ab9c71 auto
// OFFSET: 0x004D4200
uint32_t CGPlayer::DescriptorToMirrorOffset(uint32_t offset, uint32_t size, int32_t local, uint32_t base) {
    int32_t total = CGUnit::TotalFields();

    return (offset & 3) + 4 * (total + CGPlayer::GetSavedIndexFromDataIndex((offset - base) >> 2, (size + 3) >> 2, local));
}

// VERIFY: f6210798 auto
// OFFSET: 0x004F5550
uint32_t CGPlayer::GetSavedIndexFromDataIndex(uint32_t index, uint32_t count, int32_t local) {
    if (index >= FIRST_MIRROR_FIELD && index < FIRST_MIRROR_FIELD + NUM_MIRROR_FIELDS) {
        return index - FIRST_MIRROR_FIELD;
    }

    // The local table holds offsets from the start of the local fields and is strictly increasing.
    if (local && index >= NUM_PLAYER_REMOTE_FIELDS) {
        auto localEnd = CGPlayer::s_localMirrorFields.end();
        auto localMirror = std::lower_bound(CGPlayer::s_localMirrorFields.begin(), localEnd, index - NUM_PLAYER_REMOTE_FIELDS);

        if (localMirror != localEnd && *localMirror == index - NUM_PLAYER_REMOTE_FIELDS) {
            return static_cast<uint32_t>(localMirror - CGPlayer::s_localMirrorFields.begin()) + NUM_MIRROR_FIELDS;
        }
    }

    return PLAYER_END - UNIT_END;
}

// VERIFY: 25fe9486 manual
// OFFSET: 0x004F7290
float CGPlayer::GetDrunknessTurnValue() {
    int32_t drunk = this->m_player->m_playerBytes3[1];
    int32_t fakeDrunk = this->m_player->m_playerFakeInebriation;
    int32_t value = drunk > fakeDrunk ? drunk : fakeDrunk;

    if (value >= 100) {
        value = 100;
    }

    return static_cast<uint8_t>(value) * 0.01f;
}

// VERIFY: ce82abd2 manual
// OFFSET: 0x00546100
int32_t CGPlayer::HasZoneExplored(int32_t zone) {
    if (static_cast<uint32_t>(zone / 8) >= sizeof(this->m_player->m_playerExploredZones1)) {
        return 1;
    }

    return this->m_player->m_playerExploredZones1[zone / 8] & (1 << (zone % 8));
}

// VERIFY: 89fd3c87 auto
// OFFSET: 0x004F5530
int32_t CGPlayer::TotalFields() {
    return CGUnit::TotalFields() + NUM_MIRROR_FIELDS + static_cast<int32_t>(CGPlayer::s_localMirrorFields.size());
}

// VERIFY: f3b17437 auto
// OFFSET: 0x004F5540
int32_t CGPlayer::TotalRemoteFields() {
    return CGUnit::TotalFields() + NUM_MIRROR_FIELDS;
}

// VERIFY: cea78c41 auto
// OFFSET: 0x004FFD80
bool CGPlayer::IsDrunk() {
    return this->m_player->m_playerBytes3[1] || this->m_player->m_playerFakeInebriation;
}

// VERIFY: 343c96d1 manual
// OFFSET: 0x00584B00
uint32_t CGPlayer::GetBuybackPrice(uint32_t slot) {
    if (slot < 12) {
        return this->m_player->m_playerFieldBuybackPrice1[slot];
    }

    return 0;
}

// VERIFY: feec4401 manual
// OFFSET: 0x0061DCB0
bool CGPlayer::HasPvpMedal(uint32_t medal) {
    return (this->m_player->m_playerFieldPvpMedals & (1 << (medal - 1))) != 0;
}

// VERIFY: 28e0d613 manual
// OFFSET: 0x004F72E0
bool CGPlayer::HasAuraVision(uint8_t vision) {
    return (reinterpret_cast<const uint8_t*>(&this->m_player->m_playerFieldBytes2)[3] & (1 << (vision - 1))) != 0;
}

// VERIFY: d70d997f manual
// OFFSET: 0x005E0870
PlayerQuestLogEntry* CGPlayer::GetQuestLogEntry(uint32_t slot) {
    if (slot >= NUM_QUEST_LOG_SLOTS) {
        return nullptr;
    }

    return &this->m_player->m_playerQuestLog[slot];
}
