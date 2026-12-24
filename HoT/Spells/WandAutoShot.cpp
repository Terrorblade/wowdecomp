#include "HoT/Spells/WandAutoShot.h"
#include "Engine/Source/Os/TimeManager.h"
#include "WoW/Common/ComponentCore/Types.h"
#include "WoW/Source/DB/DBClient/DBClient.h"
#include "WoW/Source/DB/Rec/SpellRec.h"
#include "WoW/Source/Magic/MagicClient/Spell_C.h"
#include "WoW/Source/Object/ObjectClient/Player_C.h"
#include "WoW/Source/Ui/SpellBookFrame.h"

namespace HoT::WandAutoShot {

static const int32_t SPELL_AUTO_SHOT = 75;
static const int32_t SPELL_SHOOT_WAND = 5019;

// Covers the gap between the end of a cast bar and the server finishing the spell.
static const uint32_t SPELL_GRACE_MS = 200;
// How long an unanswered spell counts as busy, an on next swing spell stays unanswered until the swing.
static const uint32_t PENDING_MAX_MS = 1000;

static uint32_t s_pendingSpell = 0;
static uint8_t s_pendingCastCount = 0;
static uint32_t s_pendingSinceMs = 0;
static uint32_t s_lastBusyMs = 0;
static bool s_busy = false;

// The server refuses both shots during a cast, and the client then believes Auto Shot is repeating and never retries.
// Only Shoot interrupts a channel.
static bool ShouldWaitForSpell(uint32_t now, bool busy, uint32_t pendingSpell, uint8_t pendingCastCount) {
    if (pendingSpell != s_pendingSpell || pendingCastCount != s_pendingCastCount) {
        s_pendingSpell = pendingSpell;
        s_pendingCastCount = pendingCastCount;
        s_pendingSinceMs = now;
    }

    if (busy || (pendingSpell && now - s_pendingSinceMs < PENDING_MAX_MS)) {
        s_busy = true;
        s_lastBusyMs = now;
    } else if (now - s_lastBusyMs >= SPELL_GRACE_MS) {
        s_busy = false;
    }

    return s_busy;
}

static bool IsPlayerBusy(const CGPlayer_C* player, bool wand) {
    uint32_t now = OsGetAsyncTimeMs();
    bool casting = player->m_castingSpellId && static_cast<int32_t>(now - player->m_castEndTime) < 0;
    bool channeling = wand && player->m_channelSpellId && static_cast<int32_t>(now - player->m_channelEndTime) < 0;
    const PendingSpellCast* pending = Spell_C_GetNewestPendingSpell(player->m_obj->m_guid, SPELL_SHOOT_WAND, SPELL_AUTO_SHOT);
    return ShouldWaitForSpell(now, casting || channeling, pending ? pending->m_data.m_spellId : 0, pending ? pending->m_data.m_castCount : 0);
}

static bool HasUsableWand(CGPlayer_C* player) {
    SpellRec shoot;
    return player->IsSpellKnown(SPELL_SHOOT_WAND) && g_spellDB.GetRecord(SPELL_SHOOT_WAND, &shoot) && player->EquippedItemMeetSpellRequirements(&shoot, INVSLOT_MASK_RANGED);
}

bool SelectSpell(CGPlayer_C* player) {
    int32_t spellId = CGSpellBook::m_autoRangedSpell;

    if (spellId != SPELL_AUTO_SHOT && spellId != SPELL_SHOOT_WAND) {
        return true;
    }

    bool wand = HasUsableWand(player);
    CGSpellBook::m_autoRangedSpell = wand ? SPELL_SHOOT_WAND : SPELL_AUTO_SHOT;
    return !IsPlayerBusy(player, wand);
}

void OnSpellForgotten(int32_t spellId) {
    if (spellId == SPELL_AUTO_SHOT && CGSpellBook::m_autoRangedSpell == SPELL_SHOOT_WAND) {
        CGSpellBook::m_autoRangedSpell = 0;
    }
}

}
