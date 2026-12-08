#include "Unit.h"
#include "WoW/Source/Object/CMoveSpline.h"
#include "WoW/Source/Object/Movement.h"
#include "WoW/Source/Object/Object.h"
#include "WoW/Source/DB/Rec/EmotesRec.h"
#include "WoW/Source/Object/Types.h"

// STATIC: 0x00AC49D8
static constexpr bool IsUnsavedUnitField(uint32_t field) {
    switch (field) {
        case UNIT_FIELD_CREATEDBY:
        case UNIT_FIELD_CREATEDBY + 1:
        case UNIT_FIELD_BOUNDINGRADIUS:
        case UNIT_FIELD_COMBATREACH:
        case UNIT_FIELD_NATIVEDISPLAYID:
        case UNIT_MOD_CAST_SPEED:
        case UNIT_CREATED_BY_SPELL:
        case UNIT_FIELD_BASE_MANA:
        case UNIT_FIELD_BASE_HEALTH:
            return true;

        default:
            return field >= UNIT_FIELD_POSSTAT0 && field <= UNIT_FIELD_NEGSTAT4;
    }
}

static_assert(CountMirrorFields(UNIT_FIELD_CHARM, UNIT_END, IsUnsavedUnitField) == 124, "unit mirror fields");
const std::array<uint32_t, 124> CGUnit::s_mirrorFieldIndices = BuildMirrorFieldList<124>(OBJECT_END, UNIT_FIELD_CHARM, UNIT_END, IsUnsavedUnitField);

// VERIFY: af22e65c auto
// OFFSET: 0x004F52D0
uint32_t CGUnit::MirrorIndexFromFieldIndex(uint32_t fieldIndex) {
    for (uint32_t i = 0; i < s_mirrorFieldIndices.size(); i++) {
        if (s_mirrorFieldIndices[i] == fieldIndex) {
            return i;
        }
    }

    return UNIT_END - OBJECT_END;
}

// VERIFY: 2461627f manual
// OFFSET: 0x004F53D0
bool CGUnit::CanSwim() const {
    uint32_t flags = this->m_unit->m_unitFieldFlags;

    if (flags & UNIT_FLAG_CANNOT_SWIM) {
        return false;
    }

    if ((flags & UNIT_FLAG_PLAYER_CONTROLLED) || (flags & UNIT_FLAG_PET_IN_COMBAT) || (flags & UNIT_FLAG_EVADING_HOME)) {
        return true;
    }

    return (flags >> 15) & 1;
}

// VERIFY: a616de1f manual
// OFFSET: 0x004F5410
int32_t CGUnit::CanPlayEmote(uint32_t emoteFlags, int32_t targeted, int32_t* standUp) const {
    *standUp = 0;

    if (targeted && (emoteFlags & EMOTE_FLAG_DISALLOW_TARGETED)) {
        return 0;
    }

    if ((emoteFlags & EMOTE_FLAG_REQUIRES_STANDING) && this->m_unit->m_unitFieldBytes1[0]) {
        return 0;
    }

    if ((emoteFlags & EMOTE_FLAG_DISALLOW_SWIMMING) && (this->m_movement->m_flags & MOVEMENTFLAG_SWIMMING)) {
        return 0;
    }

    if (emoteFlags & EMOTE_FLAG_DISALLOW_FLYING) {
        CMoveSpline* spline = this->m_movement->m_spline;

        if (spline && !(spline->m_flags & SPLINEFLAG_NO_SPLINE) && (spline->m_flags & SPLINEFLAG_FLYING)) {
            return 0;
        }

        if (this->m_movement->m_flags & MOVEMENTFLAG_FLYING) {
            return 0;
        }
    }

    if (!(emoteFlags & EMOTE_FLAG_ALLOW_SLEEPING_OR_DEAD)) {
        uint8_t standState = this->m_unit->m_unitFieldBytes1[0];

        if (standState == UNIT_SLEEPING || standState == UNIT_DEAD) {
            return 0;
        }
    }

    if ((emoteFlags & EMOTE_FLAG_STAND_UP_ON_ACTIVE_MOVEMENT) && (this->m_movement->m_flags & MOVEMENTFLAG_ACTIVE_MASK)) {
        *standUp = 1;
    }

    return 1;
}

// VERIFY: 4f508d75 auto
// OFFSET: 0x004F54D0
void CGUnit::GetResistanceAndBuffs(int32_t school, int32_t* baseValue, int32_t* total, int32_t* effective, int32_t* positive, int32_t* negative) const {
    int32_t resistance = this->m_unit->m_unitFieldResistances[school];
    *effective = resistance;
    *total = resistance;
    *positive = this->m_unit->m_unitFieldResistancebuffmodspositive[school];
    *negative = this->m_unit->m_unitFieldResistancebuffmodsnegative[school];
    *baseValue = *total - *positive - *negative;

    if (*total < 0) {
        *effective = 0;
        *total = 0;
    }
}

// VERIFY: fca45f02 auto
// OFFSET: 0x004F5F20
const WOWGUID* CGUnit::GetCharmerOrCreatorGuid() const {
    CGUnitData* unit = this->m_unit;

    if (unit->m_unitFieldCharmedby) {
        return &unit->m_unitFieldCharmedby;
    }

    return &unit->m_unitFieldCreatedby;
}

// VERIFY: 5d850478 auto
// OFFSET: 0x004F5F40
float CGUnit::GetMeleeRange(const CGUnit* target) const {
    float range = target->m_unit->m_unitFieldCombatreach + this->m_unit->m_unitFieldCombatreach + 1.3333334f;

    if (range < 5.0f) {
        return 5.0f;
    }

    return range;
}

// VERIFY: 803010fd manual
// OFFSET: 0x005774B0
int32_t CGUnit::GetEffectiveStat(int32_t stat) const {
    return this->m_unit->m_unitFieldStat[stat] < 0 ? 0 : this->m_unit->m_unitFieldStat[stat];
}

// VERIFY: 4fc14c7a manual
// OFFSET: 0x00716160
int32_t CGUnit::HasAuraState(int32_t state) const {
    return (this->m_unit->m_unitFieldAurastate & (1 << (state - 1))) != 0;
}

// VERIFY: a8bc343d manual
// OFFSET: 0x004F5290
int32_t CGUnit::IsOnFlyingSpline() const {
    CMoveSpline* spline = this->m_movement->m_spline;

    if (spline && !(spline->m_flags & SPLINEFLAG_NO_SPLINE) && (spline->m_flags & SPLINEFLAG_FLYING)) {
        return 1;
    }

    return 0;
}

// VERIFY: dd6976d0 auto
// OFFSET: 0x005F9810
int32_t CGUnit::IsOnSpline() const {
    CMoveSpline* spline = this->m_movement->m_spline;
    return spline && !(spline->m_flags & SPLINEFLAG_NO_SPLINE);
}

// VERIFY: ea2cbe01 auto
// OFFSET: 0x005FEE10
int32_t CGUnit::IsJumping() const {
    return (this->m_movement->m_flags & MOVEMENTFLAG_FALLING) && 0.0f != this->m_movement->m_fallVelocity;
}

// VERIFY: 4e64bda0 auto
// OFFSET: 0x005FA9E0
int32_t CGUnit::CanMove() const {
    return this->m_unit->m_unitFieldHealth > 0 && !(this->m_movement->m_flags & (MOVEMENTFLAG_ONTRANSPORT | MOVEMENTFLAG_ROOT | MOVEMENTFLAG_PENDING_ROOT)) && this->m_unit->m_unitFieldBytes1[0] != UNIT_DEAD;
}

// VERIFY: 68641d42 auto
// OFFSET: 0x004D4240
uint32_t CGUnit::DescriptorToMirrorOffset(uint32_t offset, uint32_t unused_a2, uint32_t unused_a3, uint32_t base) {
    int32_t objectFields = CGObject::TotalFieldsSaved();
    return (offset & 3) + 4 * (objectFields + MirrorIndexFromFieldIndex((offset - base) >> 2));
}

// VERIFY: 93ca7f49 auto
// OFFSET: 0x004F52C0
int32_t CGUnit::TotalFields() {
    return CGObject::TotalFieldsSaved() + static_cast<int32_t>(sizeof(s_mirrorFieldIndices) / sizeof(s_mirrorFieldIndices[0]));
}

// VERIFY: 65e96d9b auto
// OFFSET: 0x005F97F0
float CGUnit::GetFacing(float facing) const {
    return this->m_movement->GetFacing(facing);
}

// VERIFY: 5712b6fb manual
// OFFSET: 0x004F5300
float __stdcall CGUnit::GetPowerRegenBase(POWER_TYPE powerType, uint8_t inCombat) {
    static float s_regen[7][2] = {
        { 0.0f, 0.0f },
        { -12.5f, 0.0f },
        { 5.0f, 5.0f },
        { 10.0f, 10.0f },
        { 0.0f, 0.0f },
        { 0.0f, 0.0f },
        { -12.5f, 0.0f }
    };

    return s_regen[powerType][inCombat];
}

// VERIFY: 5dbc6590 auto
// OFFSET: 0x004F5390
float CGUnit::GetPowerRegen(POWER_TYPE powerType, bool inCombat) const {
    if (inCombat) {
        return CGUnit::GetPowerRegenBase(powerType, 1) + this->m_unit->m_unitFieldPowerRegenInterruptedFlatModifier[powerType];
    }

    return CGUnit::GetPowerRegenBase(powerType, 0) + this->m_unit->m_unitFieldPowerRegenFlatModifier[powerType];
}

// VERIFY: 90149eb1 manual
// OFFSET: 0x004F7250
bool CGUnit::IsPossessedBy(const WOWGUID& guid) const {
    return (this->m_unit->m_unitFieldFlags & UNIT_FLAG_POSSESSED) && *this->GetCharmerOrCreatorGuid() == guid;
}

// VERIFY: 3c755101 auto
// OFFSET: 0x00716140
bool CGUnit::HasCreator() const {
    return this->m_unit->m_unitFieldCreatedby.m_guid != 0;
}

// VERIFY: 94ea7916 auto
// OFFSET: 0x0053B8C0
bool CGUnit::HasSummoner() const {
    return this->m_unit->m_unitFieldSummonedby.m_guid != 0;
}

// VERIFY: 00a60867 manual
// OFFSET: 0x004F5F80
bool CGUnit::IsGuildMaster() const {
    uint32_t flags = this->m_unit->m_unitNpcFlags;
    return (flags & UNIT_NPC_FLAG_PETITIONER) && (flags & UNIT_NPC_FLAG_TABARD_DESIGNER);
}

// VERIFY: 124e37fd auto
// OFFSET: 0x004F5F00
bool CGUnit::IsCharmed() const {
    return this->m_unit->m_unitFieldCharmedby != WOWGUID();
}

// VERIFY: 2ed8af1f manual
// OFFSET: 0x005EE050
int32_t CGUnit::GetSpellCostModifier(int32_t schoolMask) const {
    int32_t result = 0;
    bool found = false;

    for (uint32_t i = 0; i < sizeof(this->m_unit->m_unitFieldPowerCostModifier) / sizeof(this->m_unit->m_unitFieldPowerCostModifier[0]); i++) {
        if (((1 << i) & schoolMask) && (!found || this->m_unit->m_unitFieldPowerCostModifier[i] < result)) {
            result = this->m_unit->m_unitFieldPowerCostModifier[i];
            found = true;
        }
    }

    return result;
}

// VERIFY: 335247cb manual
// OFFSET: 0x005EE0B0
float CGUnit::GetSpellCostMultiplier(int32_t schoolMask) const {
    float result = 0.0f;
    bool found = false;

    for (uint32_t i = 0; i < sizeof(this->m_unit->m_unitFieldPowerCostMultiplier) / sizeof(this->m_unit->m_unitFieldPowerCostMultiplier[0]); i++) {
        if (((1 << i) & schoolMask) && (!found || result > this->m_unit->m_unitFieldPowerCostMultiplier[i])) {
            result = this->m_unit->m_unitFieldPowerCostMultiplier[i];
            found = true;
        }
    }

    return result + 1.0f;
}

// VERIFY: 43c5b8ef auto
// OFFSET: 0x0058AAB0
int32_t CGUnit::GetQuestGreenRange() const {
    static const int32_t s_questGreenRange[20] = { 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8 };
    uint32_t band = static_cast<int32_t>(this->m_unit->m_unitFieldLevel) / 5;
    return band < 20 ? s_questGreenRange[band] : 8;
}

// VERIFY: 467ea880 manual
// OFFSET: 0x00716190
bool CGUnit::IsSitting() const {
    uint8_t standState = this->m_unit->m_unitFieldBytes1[0];
    return standState == UNIT_SITTING || (standState >= UNIT_FIRSTCHAIRSIT && standState <= UNIT_FIRSTCHAIRSIT + UNIT_NUMCHAIRSTATES - 1);
}

// VERIFY: 01cf0dc8 auto
// OFFSET: 0x006FED70
C3Vector CGUnit::GetVelocity() const {
    float speed = this->m_movement->m_currentSpeed;
    return C3Vector(this->m_movement->m_moveDir.x * speed, this->m_movement->m_moveDir.y * speed, speed * this->m_movement->m_moveDir.z);
}
