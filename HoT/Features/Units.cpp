#include "HoT/Features/Units.h"
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <unordered_map>
#include <vector>
#include "Engine/Source/FrameScript/FrameScript.h"
#include "Engine/Source/Os/TimeManager.h"
#include "HoT/Core/CVars.h"
#include "HoT/Core/Modules.h"
#include "HoT/DB/Tables.h"
#include "HoT/Lua/Script.h"
#include "HoT/Net/Handlers.h"
#include "HoT/Net/Opcodes.h"
#include "HoT/Net/Packet.h"
#include "WoW/Source/DB/DBClient/DBClient.h"
#include "WoW/Source/Object/ObjectClient/AuraData.h"
#include "WoW/Source/Object/ObjectClient/Player_C.h"
#include "WoW/Source/ObjectMgrClient/ObjectMgrClient.h"
#include "WoW/Source/Ui/NamePlateFrame.h"
#include "WoW/Source/Ui/ScriptEvents.h"
#include "WoW/Source/UIUtil/Tooltip.h"
#include "WoW/Source/Magic/MagicClient/SpellEnums.h"

namespace {

struct GuidHash {
    size_t operator()(const WOWGUID& guid) const {
        return std::hash<uint64_t>()(guid.m_guid);
    }
};

template <typename T>
using GuidMap = std::unordered_map<WOWGUID, T, GuidHash>;

const uint32_t NUM_AURA_SLOTS = 64;

void SignalUnitEvent(const char* name, WOWGUID guid) {
    int32_t count = 0;
    char** tokens = Script_GetTokenIDsFromGUID(guid, &count);

    for (int32_t i = 0; tokens && i < count; i++) {
        HoT::Lua::SignalEvent(name, "%s", tokens[i]);
    }
}

WOWGUID GuidFromToken(const char* token) {
    WOWGUID guid = WOWGUID();

    if (token && *token) {
        Script_GetGUIDFromToken(token, guid, false);
    }

    return guid;
}

}

namespace HoT::HealPrediction {

void OnAuraValuesReceived(WOWGUID guid, const AuraValues::Values& values);

}

namespace HoT::AuraValues {

static const uint32_t REQUEST_INTERVAL_MS = 1000;
static const uint32_t STALE_AFTER_MS = 3000;
static const uint32_t MAX_BACKOFF_SHIFT = 5;
static const size_t PRUNE_UNIT_THRESHOLD = 256;
static const uint32_t PRUNE_AGE_MS = 60000;
static const uint32_t PRUNE_INTERVAL_MS = 5000;

struct Entry {
    Values m_values = {};
    uint32_t m_lastRequestMs = 0;
    uint32_t m_receivedMs = 0;
    uint8_t m_unansweredRequests = 0;
    bool m_haveData = false;
};

struct TooltipCall {
    WOWGUID m_unit;
    int32_t m_slot;
    uint32_t m_spellId;
    CGTooltip* m_tooltip;
    bool m_valid;
};

static GuidMap<std::unordered_map<uint8_t, Entry>> s_entries;
static TooltipCall s_pending;
static TooltipCall s_active;
static TooltipCall s_displayed;
static uint32_t s_lastPruneMs;

static void ClearAll() {
    s_entries.clear();
    s_pending = TooltipCall();
    s_active = TooltipCall();
    s_displayed = TooltipCall();
}

static void SendRequest(WOWGUID guid, uint8_t slot) {
    Net::Packet packet(Net::CMSG_AURA_VALUES_REQUEST);
    packet.PutUInt64(guid.m_guid);
    packet.PutUInt8(slot);
    packet.Send();
}

static void PruneIfLarge() {
    if (s_entries.size() < PRUNE_UNIT_THRESHOLD) {
        return;
    }

    uint32_t now = OsGetAsyncTimeMs();

    if (now - s_lastPruneMs < PRUNE_INTERVAL_MS) {
        return;
    }

    s_lastPruneMs = now;

    for (auto unit = s_entries.begin(); unit != s_entries.end();) {
        for (auto slot = unit->second.begin(); slot != unit->second.end();) {
            slot = now - slot->second.m_receivedMs > PRUNE_AGE_MS ? unit->second.erase(slot) : std::next(slot);
        }

        unit = unit->second.empty() ? s_entries.erase(unit) : std::next(unit);
    }
}

void RecordTooltipCall(const CGUnit_C* unit, int32_t slot) {
    s_pending = TooltipCall();

    if (unit && slot >= 0 && slot < static_cast<int32_t>(NUM_AURA_SLOTS)) {
        s_pending.m_unit = unit->m_obj->m_guid;
        s_pending.m_slot = slot;
        s_pending.m_valid = true;
    }
}

TooltipScope::TooltipScope(CGTooltip* tooltip, int32_t spellId) {
    s_active = s_pending;
    s_pending = TooltipCall();
    s_active.m_tooltip = tooltip;
    s_active.m_spellId = static_cast<uint32_t>(spellId);
}

TooltipScope::~TooltipScope() {
    s_displayed = s_active;
    s_active = TooltipCall();
}

static const Values* ResolveActive(uint32_t spellId) {
    if (!s_active.m_valid || s_active.m_spellId != spellId) {
        return nullptr;
    }

    uint32_t now = OsGetAsyncTimeMs();
    Entry& entry = s_entries[s_active.m_unit][static_cast<uint8_t>(s_active.m_slot)];
    bool stale = !entry.m_haveData || now - entry.m_receivedMs >= STALE_AFTER_MS;

    if (stale && now - entry.m_lastRequestMs >= REQUEST_INTERVAL_MS) {
        entry.m_lastRequestMs = now;
        SendRequest(s_active.m_unit, static_cast<uint8_t>(s_active.m_slot));
    }

    if (!entry.m_haveData || entry.m_values.m_spellId != spellId) {
        return nullptr;
    }

    return &entry.m_values;
}

bool GetActiveAmount(uint32_t spellId, uint32_t effectIndex, int32_t& out) {
    if (effectIndex < 1 || effectIndex > NUM_AURA_EFFECTS) {
        return false;
    }

    const Values* values = ResolveActive(spellId);
    uint32_t index = effectIndex - 1;

    if (!values || !(values->m_effectMask & (1u << index))) {
        return false;
    }

    out = values->m_amounts[index];
    return true;
}

bool GetActiveAbsorb(uint32_t spellId, const SpellRec* spell, int32_t& out) {
    const Values* values = ResolveActive(spellId);

    if (!values) {
        return false;
    }

    for (uint32_t i = 0; spell && i < NUM_AURA_EFFECTS; i++) {
        int32_t aura = spell->m_effectAura[i];

        if ((aura == SPELL_AURA_SCHOOL_ABSORB || aura == SPELL_AURA_MANA_SHIELD) && (values->m_effectMask & (1u << i))) {
            out = values->m_amounts[i];
            return true;
        }
    }

    for (uint32_t i = 0; i < NUM_AURA_EFFECTS; i++) {
        if (values->m_effectMask & (1u << i)) {
            out = values->m_amounts[i];
            return true;
        }
    }

    return false;
}

bool GetActiveStacks(uint32_t spellId, int32_t& out) {
    const Values* values = ResolveActive(spellId);

    if (!values) {
        return false;
    }

    out = values->m_stacks;
    return true;
}

bool GetActivePeriod(uint32_t spellId, uint32_t effectIndex, uint32_t& outMs) {
    if (effectIndex < 1 || effectIndex > NUM_AURA_EFFECTS) {
        return false;
    }

    const Values* values = ResolveActive(spellId);
    uint32_t index = effectIndex - 1;

    if (!values || !(values->m_periodMask & (1u << index))) {
        return false;
    }

    outMs = values->m_periodsMs[index];
    return true;
}

bool GetSlotValues(WOWGUID guid, uint8_t slot, uint32_t spellId, Values& out) {
    if (!guid || slot >= NUM_AURA_SLOTS) {
        return false;
    }

    Entry& entry = s_entries[guid][slot];

    if (entry.m_haveData && entry.m_values.m_spellId == spellId) {
        out = entry.m_values;
        return true;
    }

    uint32_t shift = entry.m_unansweredRequests < MAX_BACKOFF_SHIFT ? entry.m_unansweredRequests : MAX_BACKOFF_SHIFT;
    uint32_t now = OsGetAsyncTimeMs();

    if (now - entry.m_lastRequestMs >= (REQUEST_INTERVAL_MS << shift)) {
        entry.m_lastRequestMs = now;

        if (entry.m_unansweredRequests < 0xFF) {
            entry.m_unansweredRequests++;
        }

        SendRequest(guid, slot);
    }

    return false;
}

static int32_t Packet_SMSG_AURA_VALUES(void* param, NETMESSAGE msgId, uint32_t time, CDataStore* msg) {
    Net::Packet packet(msg);
    WOWGUID guid = { packet.GetUInt64() };
    uint8_t slot = packet.GetUInt8();

    Values values = {};
    values.m_spellId = packet.GetUInt32();
    values.m_effectMask = packet.GetUInt8();
    values.m_stacks = packet.GetUInt8();

    if (!guid || slot >= NUM_AURA_SLOTS) {
        return 1;
    }

    for (uint32_t i = 0; i < NUM_AURA_EFFECTS; i++) {
        if (values.m_effectMask & (1u << i)) {
            values.m_amounts[i] = packet.GetInt32();
        }
    }

    if (packet.Remaining() >= sizeof(uint8_t)) {
        values.m_periodMask = packet.GetUInt8();

        for (uint32_t i = 0; i < NUM_AURA_EFFECTS; i++) {
            if ((values.m_periodMask & (1u << i)) && packet.Remaining() >= sizeof(uint32_t)) {
                values.m_periodsMs[i] = packet.GetUInt32();
            } else {
                values.m_periodMask &= static_cast<uint8_t>(~(1u << i));
            }
        }
    }

    Entry& entry = s_entries[guid][slot];
    bool sameAura = entry.m_haveData && entry.m_values.m_spellId == values.m_spellId;

    for (uint32_t i = 0; i < NUM_AURA_EFFECTS; i++) {
        bool grew = values.m_amounts[i] > entry.m_values.m_amounts[i];
        values.m_peakAmounts[i] = sameAura && !grew ? entry.m_values.m_peakAmounts[i] : values.m_amounts[i];
    }

    entry.m_values = values;
    entry.m_receivedMs = OsGetAsyncTimeMs();
    entry.m_unansweredRequests = 0;
    entry.m_haveData = true;

    HealPrediction::OnAuraValuesReceived(guid, values);

    const TooltipCall& shown = s_displayed;

    if (shown.m_valid && shown.m_unit == guid && shown.m_slot == slot && shown.m_spellId == values.m_spellId && shown.m_tooltip && shown.m_tooltip->m_isVisible) {
        Lua::SignalEvent("HOT_AURA_VALUES_UPDATED", nullptr);
    }

    return 1;
}

class AuraValuesModule : public Module {
    public:
    const char* Name() const override {
        return "AuraValues";
    }

    void OnInitializeGlobal() override {
        Net::RegisterWorldHandler(Net::SMSG_AURA_VALUES, Packet_SMSG_AURA_VALUES);
    }

    void OnEnterWorld() override {
        ClearAll();
    }

    void OnLoadingScreenStarted() override {
        ClearAll();
    }

    void OnIdle() override {
        PruneIfLarge();
    }
};

Module* GetModule() {
    static AuraValuesModule module;
    return &module;
}

}

namespace HoT::HealPrediction {

static const uint32_t INCOMING_HEAL_GRACE_MS = 1500;
static const uint32_t ALL_SCHOOLS = 0x7F;

struct IncomingHeal {
    WOWGUID m_caster;
    uint32_t m_spellId;
    uint32_t m_amount;
    uint32_t m_castEndMs;
    uint32_t m_expiresMs;
};

struct SpellEffects {
    uint8_t m_absorbMask;
    uint8_t m_healAbsorbMask;
    uint8_t m_periodicHealMask;
    uint8_t m_pctPeriodicHealMask;
    int32_t m_schools[AuraValues::NUM_AURA_EFFECTS];
};

struct AbsorbAura {
    uint32_t m_spellId;
    WOWGUID m_caster;
    uint32_t m_amount;
    uint32_t m_maxAmount;
    uint32_t m_schoolMask;
    bool m_healAbsorb;
    bool m_known;
};

static GuidMap<std::vector<IncomingHeal>> s_incomingHeals;
static std::unordered_map<uint32_t, SpellEffects> s_spellEffects;
static std::vector<uint32_t> s_absorbSpells;
static std::vector<uint32_t> s_healAbsorbSpells;
static bool s_absorbSpellsBuilt;

static SpellEffects ReadEffects(int32_t spellId) {
    SpellEffects effects = {};
    SpellRec spell;
    bool found = g_spellDB.GetRecordPrefix(spellId, &spell, offsetof(SpellRec, m_effectMiscValue) + sizeof(spell.m_effectMiscValue));

    for (uint32_t i = 0; found && i < AuraValues::NUM_AURA_EFFECTS; i++) {
        int32_t aura = spell.m_effectAura[i];
        uint8_t bit = static_cast<uint8_t>(1u << i);
        effects.m_schools[i] = spell.m_effectMiscValue[i];

        if (aura == SPELL_AURA_SCHOOL_ABSORB || aura == SPELL_AURA_MANA_SHIELD) {
            effects.m_absorbMask |= bit;
        } else if (aura == SPELL_AURA_SCHOOL_HEAL_ABSORB) {
            effects.m_healAbsorbMask |= bit;
        } else if (aura == SPELL_AURA_PERIODIC_HEAL) {
            effects.m_periodicHealMask |= bit;
        } else if (aura == SPELL_AURA_OBS_MOD_HEALTH) {
            effects.m_pctPeriodicHealMask |= bit;
        }
    }

    return effects;
}

static const SpellEffects& EffectsFor(uint32_t spellId) {
    auto it = s_spellEffects.find(spellId);

    if (it != s_spellEffects.end()) {
        return it->second;
    }

    return s_spellEffects.emplace(spellId, ReadEffects(static_cast<int32_t>(spellId))).first->second;
}

static void BuildAbsorbSpellLists() {
    if (s_absorbSpellsBuilt || !g_spellDB.m_loaded) {
        return;
    }

    s_absorbSpellsBuilt = true;

    for (int32_t id = g_spellDB.m_minID; id <= g_spellDB.m_maxID; id++) {
        SpellEffects effects = ReadEffects(id);

        if (effects.m_absorbMask) {
            s_absorbSpells.push_back(static_cast<uint32_t>(id));
        }

        if (effects.m_healAbsorbMask) {
            s_healAbsorbSpells.push_back(static_cast<uint32_t>(id));
        }
    }
}

static CGUnit_C* UnitFromGuid(WOWGUID guid) {
    return guid ? static_cast<CGUnit_C*>(ClntObjMgrObjectPtr(guid, TYPE_UNIT, __FILE__, __LINE__)) : nullptr;
}

static uint32_t AuraSlotCount(CGUnit_C* unit) {
    uint32_t count = unit->GetAuraCount();
    return count < NUM_AURA_SLOTS ? count : NUM_AURA_SLOTS;
}

static std::vector<AbsorbAura> CollectAbsorbAuras(WOWGUID guid, uint32_t schoolMask) {
    std::vector<AbsorbAura> auras;
    CGUnit_C* unit = UnitFromGuid(guid);

    if (!unit) {
        return auras;
    }

    for (uint32_t slot = 0, count = AuraSlotCount(unit); slot < count; slot++) {
        AuraData* aura = unit->GetAura(slot);

        if (!aura || !aura->m_spellId) {
            continue;
        }

        const SpellEffects& effects = EffectsFor(aura->m_spellId);

        if (!effects.m_absorbMask && !effects.m_healAbsorbMask) {
            continue;
        }

        AuraValues::Values values;
        bool known = AuraValues::GetSlotValues(guid, static_cast<uint8_t>(slot), aura->m_spellId, values);

        for (bool healAbsorb : { false, true }) {
            uint8_t mask = healAbsorb ? effects.m_healAbsorbMask : effects.m_absorbMask;
            AbsorbAura entry = { static_cast<uint32_t>(aura->m_spellId), aura->m_creator, 0, 0, 0, healAbsorb, known };

            for (uint32_t i = 0; i < AuraValues::NUM_AURA_EFFECTS; i++) {
                uint8_t bit = static_cast<uint8_t>(1u << i);
                uint32_t school = static_cast<uint32_t>(effects.m_schools[i]);

                if (!(mask & bit) || !(school & schoolMask)) {
                    continue;
                }

                entry.m_schoolMask |= school;

                if (known && (values.m_effectMask & bit) && values.m_amounts[i] > 0) {
                    entry.m_amount += static_cast<uint32_t>(values.m_amounts[i]);
                    entry.m_maxAmount += static_cast<uint32_t>(values.m_peakAmounts[i] > values.m_amounts[i] ? values.m_peakAmounts[i] : values.m_amounts[i]);
                }
            }

            if (entry.m_schoolMask) {
                auras.push_back(entry);
            }
        }
    }

    return auras;
}

static uint32_t SumAbsorbs(WOWGUID guid, bool healAbsorb, uint32_t schoolMask) {
    uint32_t total = 0;

    for (const AbsorbAura& aura : CollectAbsorbAuras(guid, schoolMask)) {
        total += aura.m_healAbsorb == healAbsorb ? aura.m_amount : 0;
    }

    return total;
}

uint32_t GetTotalAbsorbs(WOWGUID guid) {
    return SumAbsorbs(guid, false, ALL_SCHOOLS);
}

uint32_t GetTotalHealAbsorbs(WOWGUID guid) {
    return SumAbsorbs(guid, true, ALL_SCHOOLS);
}

static void ExpireIncomingHeals(std::vector<IncomingHeal>& heals) {
    uint32_t now = OsGetAsyncTimeMs();

    for (auto heal = heals.begin(); heal != heals.end();) {
        heal = static_cast<int32_t>(now - heal->m_expiresMs) >= 0 ? heals.erase(heal) : std::next(heal);
    }
}

uint32_t GetIncomingHeals(WOWGUID guid, WOWGUID healer) {
    auto it = s_incomingHeals.find(guid);

    if (it == s_incomingHeals.end()) {
        return 0;
    }

    ExpireIncomingHeals(it->second);
    uint32_t total = 0;

    for (const IncomingHeal& heal : it->second) {
        if (!healer || heal.m_caster == healer) {
            total += heal.m_amount;
        }
    }

    if (it->second.empty()) {
        s_incomingHeals.erase(it);
    }

    return total;
}

static uint32_t GetPeriodicHealRemaining(WOWGUID guid, WOWGUID caster) {
    CGUnit_C* unit = UnitFromGuid(guid);

    if (!unit) {
        return 0;
    }

    uint32_t now = OsGetAsyncTimeMs();
    uint64_t total = 0;

    for (uint32_t slot = 0, count = AuraSlotCount(unit); slot < count; slot++) {
        AuraData* aura = unit->GetAura(slot);

        if (!aura || !aura->m_spellId || !(aura->m_flags & AURA_FLAG_HAS_DURATION) || (caster && aura->m_creator != caster)) {
            continue;
        }

        const SpellEffects& effects = EffectsFor(aura->m_spellId);
        uint8_t mask = effects.m_periodicHealMask | effects.m_pctPeriodicHealMask;
        int32_t remainingMs = static_cast<int32_t>(static_cast<uint32_t>(aura->m_endTime) - now);
        AuraValues::Values values;

        if (!mask || remainingMs <= 0 || !AuraValues::GetSlotValues(guid, static_cast<uint8_t>(slot), aura->m_spellId, values)) {
            continue;
        }

        for (uint32_t i = 0; i < AuraValues::NUM_AURA_EFFECTS; i++) {
            uint8_t bit = static_cast<uint8_t>(1u << i);

            if (!(mask & bit) || !(values.m_periodMask & bit) || !values.m_periodsMs[i] || values.m_amounts[i] <= 0) {
                continue;
            }

            uint64_t perTick = static_cast<uint64_t>(values.m_amounts[i]);

            if (effects.m_pctPeriodicHealMask & bit) {
                perTick = perTick * unit->m_unit->m_unitFieldMaxhealth / 100;
            }

            uint64_t ticks = (static_cast<uint64_t>(remainingMs) + values.m_periodsMs[i] - 1) / values.m_periodsMs[i];
            total += perTick * ticks;
        }
    }

    return total > UINT32_MAX ? UINT32_MAX : static_cast<uint32_t>(total);
}

static uint32_t SumAmounts(const SpellEffects& effects, uint8_t mask, const AuraValues::Values& values) {
    uint32_t total = 0;

    for (uint32_t i = 0; i < AuraValues::NUM_AURA_EFFECTS; i++) {
        uint8_t bit = static_cast<uint8_t>(1u << i);

        if ((mask & bit) && (values.m_effectMask & bit) && values.m_amounts[i] > 0) {
            total += static_cast<uint32_t>(values.m_amounts[i]);
        }
    }

    return total;
}

void OnAuraValuesReceived(WOWGUID guid, const AuraValues::Values& values) {
    const SpellEffects& effects = EffectsFor(values.m_spellId);
    int32_t count = 0;
    char** tokens = Script_GetTokenIDsFromGUID(guid, &count);

    for (int32_t i = 0; tokens && i < count; i++) {
        const char* token = tokens[i];
        Lua::SignalEvent("HOT_UNIT_AURA_VALUES_CHANGED", "%s%u", token, values.m_spellId);

        if (effects.m_absorbMask) {
            Lua::SignalEvent("UNIT_ABSORB_AMOUNT_CHANGED", "%s", token);
            Lua::SignalEvent("HOT_UNIT_ABSORB_AURA_CHANGED", "%s%u%u%b", token, values.m_spellId, SumAmounts(effects, effects.m_absorbMask, values), 0);
        }

        if (effects.m_healAbsorbMask) {
            Lua::SignalEvent("UNIT_HEAL_ABSORB_AMOUNT_CHANGED", "%s", token);
            Lua::SignalEvent("HOT_UNIT_ABSORB_AURA_CHANGED", "%s%u%u%b", token, values.m_spellId, SumAmounts(effects, effects.m_healAbsorbMask, values), 1);
        }
    }
}

static void FormatGuid(WOWGUID guid, char* out, size_t size) {
    snprintf(out, size, "0x%016llX", static_cast<unsigned long long>(guid.m_guid));
}

static int32_t Packet_SMSG_UNIT_HEAL_PREDICTION(void* param, NETMESSAGE msgId, uint32_t time, CDataStore* msg) {
    Net::Packet packet(msg);
    WOWGUID caster = { packet.GetUInt64() };
    WOWGUID target = { packet.GetUInt64() };
    uint32_t spellId = packet.GetUInt32();
    int32_t amount = packet.GetInt32();
    uint32_t remainingCastMs = packet.GetUInt32();

    if (!caster || !target) {
        return 1;
    }

    std::vector<IncomingHeal>& heals = s_incomingHeals[target];
    ExpireIncomingHeals(heals);

    for (auto heal = heals.begin(); heal != heals.end();) {
        heal = heal->m_caster == caster ? heals.erase(heal) : std::next(heal);
    }

    if (amount > 0) {
        uint32_t castEndMs = OsGetAsyncTimeMs() + remainingCastMs;
        heals.push_back({ caster, spellId, static_cast<uint32_t>(amount), castEndMs, castEndMs + INCOMING_HEAL_GRACE_MS });
    }

    if (heals.empty()) {
        s_incomingHeals.erase(target);
    }

    SignalUnitEvent("UNIT_HEAL_PREDICTION", target);
    return 1;
}

static int32_t Packet_SMSG_ABSORB_LOG(void* param, NETMESSAGE msgId, uint32_t time, CDataStore* msg) {
    Net::Packet packet(msg);
    WOWGUID attacker = { packet.GetUInt64() };
    WOWGUID victim = { packet.GetUInt64() };
    uint32_t spellId = packet.GetUInt32();
    WOWGUID shieldCaster = { packet.GetUInt64() };
    uint32_t shieldSpellId = packet.GetUInt32();
    uint32_t amount = packet.GetUInt32();
    int32_t remaining = packet.GetInt32();
    uint8_t flags = packet.GetUInt8();

    char attackerGuid[24];
    char victimGuid[24];
    char shieldCasterGuid[24];
    FormatGuid(attacker, attackerGuid, sizeof(attackerGuid));
    FormatGuid(victim, victimGuid, sizeof(victimGuid));
    FormatGuid(shieldCaster, shieldCasterGuid, sizeof(shieldCasterGuid));

    Lua::SignalEvent("HOT_ABSORB_LOG", "%s%s%u%s%u%u%d%b", attackerGuid, victimGuid, spellId, shieldCasterGuid, shieldSpellId, amount, remaining, (flags & 1) ? 1 : 0);
    return 1;
}

static bool ResolveUnitArg(lua_State* L, int32_t index, WOWGUID& guid) {
    guid = lua_gettop(L) >= index ? GuidFromToken(lua_tolstring(L, index, nullptr)) : WOWGUID();
    return static_cast<bool>(guid);
}

static bool ResolveOptionalUnitArg(lua_State* L, int32_t index, WOWGUID& guid) {
    guid = WOWGUID();
    return lua_gettop(L) < index || lua_isnil(L, index) || ResolveUnitArg(L, index, guid);
}

static uint32_t OptionalSchoolMask(lua_State* L, int32_t index) {
    return lua_gettop(L) >= index && lua_isnumber(L, index) ? static_cast<uint32_t>(lua_tonumber(L, index)) : ALL_SCHOOLS;
}

static void SetCasterFields(lua_State* L, WOWGUID caster) {
    const char* token = Script_GetTokenFromGUID(&caster);

    if (token && *token) {
        lua_pushstring(L, token);
        lua_setfield(L, -2, "caster");
    }

    if (caster) {
        char guid[24];
        FormatGuid(caster, guid, sizeof(guid));
        lua_pushstring(L, guid);
        lua_setfield(L, -2, "casterGUID");
    }
}

static int32_t Script_UnitGetTotalAbsorbs(lua_State* L) {
    WOWGUID guid = WOWGUID();

    if (ResolveUnitArg(L, 1, guid)) {
        lua_pushnumber(L, SumAbsorbs(guid, false, OptionalSchoolMask(L, 2)));
    } else {
        lua_pushnil(L);
    }

    return 1;
}

static int32_t Script_UnitGetTotalHealAbsorbs(lua_State* L) {
    WOWGUID guid = WOWGUID();

    if (ResolveUnitArg(L, 1, guid)) {
        lua_pushnumber(L, SumAbsorbs(guid, true, OptionalSchoolMask(L, 2)));
    } else {
        lua_pushnil(L);
    }

    return 1;
}

static int32_t Script_UnitGetIncomingHeals(lua_State* L) {
    WOWGUID guid = WOWGUID();
    WOWGUID healer = WOWGUID();

    if (!ResolveUnitArg(L, 1, guid)) {
        lua_pushnil(L);
    } else if (lua_gettop(L) >= 2 && !ResolveUnitArg(L, 2, healer)) {
        lua_pushnumber(L, 0);
    } else {
        lua_pushnumber(L, GetIncomingHeals(guid, healer));
    }

    return 1;
}

static int32_t Script_UnitGetIncomingHealList(lua_State* L) {
    WOWGUID guid = WOWGUID();

    if (!ResolveUnitArg(L, 1, guid)) {
        lua_pushnil(L);
        return 1;
    }

    GetIncomingHeals(guid, WOWGUID());
    auto it = s_incomingHeals.find(guid);
    int32_t count = it != s_incomingHeals.end() ? static_cast<int32_t>(it->second.size()) : 0;
    lua_createtable(L, count, 0);

    for (int32_t i = 0; i < count; i++) {
        const IncomingHeal& heal = it->second[i];

        lua_createtable(L, 0, 5);
        lua_pushnumber(L, heal.m_spellId);
        lua_setfield(L, -2, "spellId");
        lua_pushnumber(L, heal.m_amount);
        lua_setfield(L, -2, "amount");
        lua_pushnumber(L, heal.m_castEndMs * 0.001);
        lua_setfield(L, -2, "endTime");
        SetCasterFields(L, heal.m_caster);
        lua_rawseti(L, -2, i + 1);
    }

    return 1;
}

static int32_t Script_UnitGetPeriodicHealRemaining(lua_State* L) {
    WOWGUID guid = WOWGUID();
    WOWGUID caster = WOWGUID();

    if (!ResolveUnitArg(L, 1, guid)) {
        lua_pushnil(L);
    } else if (!ResolveOptionalUnitArg(L, 2, caster)) {
        lua_pushnumber(L, 0);
    } else {
        lua_pushnumber(L, GetPeriodicHealRemaining(guid, caster));
    }

    return 1;
}

static int32_t Script_UnitGetAbsorbAuras(lua_State* L) {
    WOWGUID guid = WOWGUID();

    if (!ResolveUnitArg(L, 1, guid)) {
        lua_pushnil(L);
        return 1;
    }

    std::vector<AbsorbAura> auras = CollectAbsorbAuras(guid, ALL_SCHOOLS);
    lua_createtable(L, static_cast<int32_t>(auras.size()), 0);

    for (size_t i = 0; i < auras.size(); i++) {
        const AbsorbAura& aura = auras[i];

        lua_createtable(L, 0, 7);
        lua_pushnumber(L, aura.m_spellId);
        lua_setfield(L, -2, "spellId");
        lua_pushnumber(L, aura.m_amount);
        lua_setfield(L, -2, "amount");
        lua_pushnumber(L, aura.m_maxAmount);
        lua_setfield(L, -2, "maxAmount");
        lua_pushnumber(L, aura.m_schoolMask);
        lua_setfield(L, -2, "schoolMask");
        lua_pushboolean(L, aura.m_healAbsorb ? 1 : 0);
        lua_setfield(L, -2, "isHealAbsorb");
        SetCasterFields(L, aura.m_caster);
        lua_rawseti(L, -2, static_cast<int32_t>(i + 1));
    }

    return 1;
}

static int32_t Script_UnitGetAbsorbBySpell(lua_State* L) {
    WOWGUID guid = WOWGUID();
    WOWGUID caster = WOWGUID();

    if (!ResolveUnitArg(L, 1, guid) || !lua_isnumber(L, 2) || !ResolveOptionalUnitArg(L, 3, caster)) {
        lua_pushnil(L);
        return 1;
    }

    uint32_t spellId = static_cast<uint32_t>(lua_tonumber(L, 2));
    uint32_t total = 0;
    uint32_t max = 0;
    bool found = false;

    for (const AbsorbAura& aura : CollectAbsorbAuras(guid, ALL_SCHOOLS)) {
        if (aura.m_spellId == spellId && (!caster || aura.m_caster == caster)) {
            total += aura.m_amount;
            max += aura.m_maxAmount;
            found = true;
        }
    }

    if (!found) {
        lua_pushnil(L);
        return 1;
    }

    lua_pushnumber(L, total);
    lua_pushnumber(L, max);
    return 2;
}

static int32_t Script_UnitAuraValues(lua_State* L) {
    WOWGUID guid = WOWGUID();
    WOWGUID caster = WOWGUID();
    CGUnit_C* unit = ResolveUnitArg(L, 1, guid) && lua_isnumber(L, 2) && ResolveOptionalUnitArg(L, 3, caster) ? UnitFromGuid(guid) : nullptr;

    if (!unit) {
        lua_pushnil(L);
        return 1;
    }

    int32_t spellId = static_cast<int32_t>(lua_tonumber(L, 2));

    for (uint32_t slot = 0, count = AuraSlotCount(unit); slot < count; slot++) {
        AuraData* aura = unit->GetAura(slot);

        if (!aura || aura->m_spellId != spellId || (caster && aura->m_creator != caster)) {
            continue;
        }

        AuraValues::Values values;

        if (!AuraValues::GetSlotValues(guid, static_cast<uint8_t>(slot), aura->m_spellId, values)) {
            break;
        }

        for (uint32_t i = 0; i < AuraValues::NUM_AURA_EFFECTS; i++) {
            if (values.m_effectMask & (1u << i)) {
                lua_pushnumber(L, values.m_amounts[i]);
            } else {
                lua_pushnil(L);
            }
        }

        lua_pushnumber(L, values.m_stacks);
        return 4;
    }

    lua_pushnil(L);
    return 1;
}

static int32_t Script_IsAbsorbSpell(lua_State* L) {
    if (!lua_isnumber(L, 1)) {
        lua_pushnil(L);
        return 1;
    }

    const SpellEffects& effects = EffectsFor(static_cast<uint32_t>(lua_tonumber(L, 1)));
    lua_pushboolean(L, effects.m_absorbMask ? 1 : 0);
    lua_pushboolean(L, effects.m_healAbsorbMask ? 1 : 0);
    return 2;
}

static int32_t Script_GetAbsorbSpells(lua_State* L) {
    BuildAbsorbSpellLists();
    const std::vector<uint32_t>& spells = lua_toboolean(L, 1) ? s_healAbsorbSpells : s_absorbSpells;
    lua_createtable(L, static_cast<int32_t>(spells.size()), 0);

    for (size_t i = 0; i < spells.size(); i++) {
        lua_pushnumber(L, spells[i]);
        lua_rawseti(L, -2, static_cast<int32_t>(i + 1));
    }

    return 1;
}

static void OnSpellReloaded(const char* stem) {
    s_spellEffects.clear();
    s_absorbSpells.clear();
    s_healAbsorbSpells.clear();
    s_absorbSpellsBuilt = false;
}

class HealPredictionModule : public Module {
    public:
    const char* Name() const override {
        return "HealPrediction";
    }

    void OnInitializeGlobal() override {
        Net::RegisterWorldHandler(Net::SMSG_UNIT_HEAL_PREDICTION, Packet_SMSG_UNIT_HEAL_PREDICTION);
        Net::RegisterWorldHandler(Net::SMSG_ABSORB_LOG, Packet_SMSG_ABSORB_LOG);
        DB::OnTableReloaded("Spell", OnSpellReloaded);

        Lua::RegisterFunction("UnitGetTotalAbsorbs", Script_UnitGetTotalAbsorbs);
        Lua::RegisterFunction("UnitGetTotalHealAbsorbs", Script_UnitGetTotalHealAbsorbs);
        Lua::RegisterFunction("UnitGetIncomingHeals", Script_UnitGetIncomingHeals);
        Lua::RegisterFunction("UnitGetIncomingHealList", Script_UnitGetIncomingHealList);
        Lua::RegisterFunction("UnitGetPeriodicHealRemaining", Script_UnitGetPeriodicHealRemaining);
        Lua::RegisterFunction("UnitGetAbsorbAuras", Script_UnitGetAbsorbAuras);
        Lua::RegisterFunction("UnitGetAbsorbBySpell", Script_UnitGetAbsorbBySpell);
        Lua::RegisterFunction("UnitAuraValues", Script_UnitAuraValues);
        Lua::RegisterFunction("IsAbsorbSpell", Script_IsAbsorbSpell);
        Lua::RegisterFunction("GetAbsorbSpells", Script_GetAbsorbSpells);

        // Read by the interface code that draws the bars.
        CVars::Register("healPredictionAbsorb", "Draw absorb shields on unit frame health bars.", "1");
        CVars::Register("healPredictionAbsorbFullHealth", "Keep drawing the absorb shield when the unit is at full health, capped at the width of the health bar.", "0");
        CVars::Register("healPredictionAbsorbText", "Show the total absorb amount as text on the health bar.", "0");
        CVars::Register("healPredictionHealText", "Show the predicted incoming heal amount as text on the health bar.", "0");
        CVars::Register("healPredictionAbsorbColor", "Tint for the absorb shield marker, as rrggbb hex.", "ffffff");
        CVars::Register("healPredictionHealAbsorbColor", "Tint for the heal absorb marker, as rrggbb hex.", "ffffff");
        CVars::Register("healPredictionMyHealColor", "Color of your own incoming heal marker, as rrggbb hex.", "00a89b");
        CVars::Register("healPredictionOtherHealColor", "Color of other players' incoming heal markers, as rrggbb hex.", "155947");
        CVars::Register("healPredictionAbsorbTextColor", "Color of the absorb amount text, as rrggbb hex.", "66b3ff");
        CVars::Register("healPredictionHealTextColor", "Color of the incoming heal amount text, as rrggbb hex.", "ffd100");
    }

    void OnEnterWorld() override {
        s_incomingHeals.clear();
    }

    void OnLoadingScreenStarted() override {
        s_incomingHeals.clear();
    }
};

Module* GetModule() {
    static HealPredictionModule module;
    return &module;
}

}

namespace HoT::UnitLevel {

static const uint32_t RETRY_INTERVAL_MS = 2000;
static const uint8_t MAX_ATTEMPTS = 4;
static const size_t PRUNE_REQUEST_THRESHOLD = 4096;
static const uint32_t PRUNE_REQUEST_AGE_MS = 600000;
static const uint32_t PRUNE_REQUEST_INTERVAL_MS = 30000;

struct Request {
    uint32_t m_lastMs;
    uint8_t m_attempts;
};

static GuidMap<uint32_t> s_playerItemLevels;
static GuidMap<uint8_t> s_playerSubClasses;
static GuidMap<uint32_t> s_creatureDungeonLevels;
static GuidMap<Request> s_requests;

static bool IsPlayerGuid(WOWGUID guid) {
    return guid && (guid.m_guid >> 48) == 0;
}

static bool WantsLevelCache(WOWGUID guid) {
    uint16_t high = static_cast<uint16_t>(guid.m_guid >> 48);
    return guid && (high == 0x0000 || high == 0xF130 || high == 0xF140 || high == 0xF150);
}

template <typename T>
static T Find(const GuidMap<T>& map, WOWGUID guid) {
    auto it = map.find(guid);
    return it != map.end() ? it->second : T();
}

bool HasPlayerItemLevel(WOWGUID guid) {
    return s_playerItemLevels.count(guid) != 0;
}

uint32_t GetPlayerItemLevel(WOWGUID guid) {
    return Find(s_playerItemLevels, guid);
}

uint8_t GetPlayerSubClass(WOWGUID guid) {
    return Find(s_playerSubClasses, guid);
}

uint32_t GetUnitLevel(WOWGUID guid) {
    auto it = s_playerItemLevels.find(guid);
    return it != s_playerItemLevels.end() ? it->second : Find(s_creatureDungeonLevels, guid);
}

static bool HasUnitLevel(WOWGUID guid) {
    return s_playerItemLevels.count(guid) || s_creatureDungeonLevels.count(guid);
}

// Exhausted requests for silent units would otherwise pile up until the next loading screen.
static void PruneRequests(uint32_t now) {
    static uint32_t s_lastPruneMs;

    if (s_requests.size() < PRUNE_REQUEST_THRESHOLD || now - s_lastPruneMs < PRUNE_REQUEST_INTERVAL_MS) {
        return;
    }

    s_lastPruneMs = now;

    for (auto it = s_requests.begin(); it != s_requests.end();) {
        it = now - it->second.m_lastMs >= PRUNE_REQUEST_AGE_MS ? s_requests.erase(it) : std::next(it);
    }
}

static void StampRequest(WOWGUID guid) {
    uint32_t now = OsGetAsyncTimeMs();

    if (!s_requests.count(guid)) {
        PruneRequests(now);
    }

    Request& request = s_requests[guid];
    request.m_lastMs = now;

    if (request.m_attempts < MAX_ATTEMPTS) {
        request.m_attempts++;
    }
}

static bool ShouldRequest(WOWGUID guid) {
    auto it = s_requests.find(guid);

    if (it == s_requests.end()) {
        return true;
    }

    return it->second.m_attempts < MAX_ATTEMPTS && OsGetAsyncTimeMs() - it->second.m_lastMs >= RETRY_INTERVAL_MS;
}

static void ForgetRequests(bool players) {
    for (auto it = s_requests.begin(); it != s_requests.end();) {
        it = IsPlayerGuid(it->first) == players ? s_requests.erase(it) : std::next(it);
    }
}

static void Send(WOWGUID guid) {
    StampRequest(guid);
    Net::Packet packet(Net::CMSG_UNIT_LEVEL_CACHE_REQUEST);
    packet.PutUInt64(guid.m_guid);
    packet.Send();
}

void SendRequest(WOWGUID guid) {
    if (WantsLevelCache(guid)) {
        s_requests.erase(guid);
        Send(guid);
    }
}

static void EnsureRequested(WOWGUID guid) {
    if (WantsLevelCache(guid) && !HasUnitLevel(guid) && ShouldRequest(guid)) {
        Send(guid);
    }
}

uint32_t GetOrRequest(WOWGUID guid) {
    uint32_t level = GetUnitLevel(guid);

    if (!level) {
        EnsureRequested(guid);
    }

    return level;
}

int32_t GetDisplayLevel(const CGUnit_C* unit, int32_t fallback) {
    uint32_t level = unit ? GetOrRequest(unit->m_obj->m_guid) : 0;
    return level ? static_cast<int32_t>(level) : fallback;
}

const ChrClassesRec* GetSubClassRecord(const CGUnit_C* unit) {
    if (!unit) {
        return nullptr;
    }

    WOWGUID guid = unit->m_obj->m_guid;
    uint8_t subClass = GetPlayerSubClass(guid);

    if (!subClass) {
        EnsureRequested(guid);
        return nullptr;
    }

    return g_chrClassesDB.GetRecord(subClass);
}

bool PushScaledLevel(lua_State* L) {
    WOWGUID guid = GuidFromToken(lua_tolstring(L, 1, nullptr));

    if (!guid || !GetOrRequest(guid)) {
        return false;
    }

    CGUnit_C* unit = static_cast<CGUnit_C*>(ClntObjMgrObjectPtr(guid, TYPE_UNIT, __FILE__, __LINE__));

    if (unit ? unit->IsBossMob() : !IsPlayerGuid(guid)) {
        return false;
    }

    lua_pushnumber(L, GetUnitLevel(guid));
    return true;
}

static void RefreshUnitDisplays(WOWGUID guid) {
    CGUnit_C* unit = static_cast<CGUnit_C*>(ClntObjMgrObjectPtr(guid, TYPE_UNIT, __FILE__, __LINE__));

    if (unit && unit->m_namePlateFrame) {
        unit->m_namePlateFrame->UpdateLevelDisplay(unit);
    }

    SignalUnitEvent("UNIT_LEVEL", guid);

    int32_t tokenCount = 0;
    Script_GetTokenIDsFromGUID(guid, &tokenCount);

    static const char* const s_viewTokens[] = { "mouseover", "target", "focus", "targettarget", "focustarget" };
    bool onScreen = tokenCount > 0;

    for (const char* token : s_viewTokens) {
        if (GuidFromToken(token) != guid) {
            continue;
        }

        onScreen = true;

        if (strcmp(token, "mouseover")) {
            Lua::SignalEvent("UNIT_LEVEL", "%s", token);
        }
    }

    if (onScreen) {
        char script[192];
        snprintf(script, sizeof(script), "if GameTooltip:IsShown() then local _,u=GameTooltip:GetUnit() if u and UnitGUID(u)==\"0x%016llX\" then GameTooltip:SetUnit(u) end end", static_cast<unsigned long long>(guid.m_guid));
        FrameScript_Execute(script, "UnitLevelCache", nullptr);
    }
}

static int32_t Packet_SMSG_UNIT_LEVEL_CACHE_RESPONSE(void* param, NETMESSAGE msgId, uint32_t time, CDataStore* msg) {
    Net::Packet packet(msg);
    WOWGUID guid = { packet.GetUInt64() };
    uint32_t value = packet.GetUInt32();

    if (!guid || !value) {
        return 1;
    }

    if (IsPlayerGuid(guid)) {
        s_playerItemLevels[guid] = value;
        s_playerSubClasses[guid] = packet.GetUInt8();

        if (guid == ClntObjMgrGetActivePlayer()) {
            Lua::SignalEvent("HOT_PLAYER_ITEM_LEVEL", "%u", value);
        }
    } else {
        s_creatureDungeonLevels[guid] = value;
    }

    s_requests.erase(guid);
    RefreshUnitDisplays(guid);
    return 1;
}

// Returns nil while the value is being requested.
template <bool PlayerOnly, bool SubClass>
static int32_t Script_GetCachedLevel(lua_State* L) {
    const char* token = lua_tolstring(L, 1, nullptr);
    WOWGUID guid = GuidFromToken(token ? token : (SubClass ? "player" : nullptr));
    bool known = PlayerOnly ? HasPlayerItemLevel(guid) : HasUnitLevel(guid);

    if (!guid) {
        lua_pushnil(L);
    } else if (!known) {
        EnsureRequested(guid);
        lua_pushnil(L);
    } else {
        lua_pushnumber(L, SubClass ? GetPlayerSubClass(guid) : PlayerOnly ? GetPlayerItemLevel(guid) : GetUnitLevel(guid));
    }

    return 1;
}

static int32_t Script_GetOurItemLevel(lua_State* L) {
    WOWGUID guid = ClntObjMgrGetActivePlayer();

    if (!guid) {
        lua_pushnil(L);
    } else if (!HasPlayerItemLevel(guid)) {
        EnsureRequested(guid);
        lua_pushnil(L);
    } else {
        lua_pushnumber(L, GetPlayerItemLevel(guid));
    }

    return 1;
}

class UnitLevelModule : public Module {
    public:
    const char* Name() const override {
        return "UnitLevel";
    }

    void OnInitializeGlobal() override {
        Net::RegisterWorldHandler(Net::SMSG_UNIT_LEVEL_CACHE_RESPONSE, Packet_SMSG_UNIT_LEVEL_CACHE_RESPONSE);

        Lua::RegisterFunction("GetUnitItemLevel", Script_GetCachedLevel<true, false>);
        Lua::RegisterFunction("GetUnitDungeonLevel", Script_GetCachedLevel<false, false>);
        Lua::RegisterFunction("GetUnitSubclass", Script_GetCachedLevel<true, true>);
        Lua::RegisterFunction("GetOurItemLevel", Script_GetOurItemLevel);
    }

    void OnEnterWorld() override {
        s_playerItemLevels.clear();
        s_playerSubClasses.clear();
        s_creatureDungeonLevels.clear();
        s_requests.clear();
    }

    void OnLoadingScreenStarted() override {
        s_creatureDungeonLevels.clear();
        ForgetRequests(false);
    }
};

Module* GetModule() {
    static UnitLevelModule module;
    return &module;
}

}

namespace HoT::UnitOwner {

static const uint32_t MAX_OWNER_DEPTH = 4;

static bool ParseGuidString(const char* text, WOWGUID& guid) {
    if (!text || text[0] != '0' || (text[1] != 'x' && text[1] != 'X')) {
        return false;
    }

    char* end = nullptr;
    guid.m_guid = std::strtoull(text + 2, &end, 16);
    return end && !*end && guid;
}

static WOWGUID DirectOwner(const CGUnit_C* unit) {
    const CGUnitData* data = unit->m_unit;

    if (data->m_unitFieldCharmedby) {
        return data->m_unitFieldCharmedby;
    }

    if (data->m_unitFieldSummonedby) {
        return data->m_unitFieldSummonedby;
    }

    return data->m_unitFieldCreatedby;
}

WOWGUID GetTopOwner(WOWGUID guid) {
    WOWGUID owner = WOWGUID();

    for (uint32_t depth = 0; depth < MAX_OWNER_DEPTH && guid; depth++) {
        CGUnit_C* unit = static_cast<CGUnit_C*>(ClntObjMgrObjectPtr(guid, TYPE_UNIT, __FILE__, __LINE__));

        if (!unit) {
            break;
        }

        WOWGUID next = DirectOwner(unit);

        if (!next || next == guid) {
            break;
        }

        owner = next;
        guid = next;
    }

    return owner;
}

static int32_t Script_UnitOwnerGUID(lua_State* L) {
    const char* text = lua_tolstring(L, 1, nullptr);
    WOWGUID guid = WOWGUID();

    if (!ParseGuidString(text, guid)) {
        guid = GuidFromToken(text);
    }

    WOWGUID owner = GetTopOwner(guid);

    if (!owner) {
        lua_pushnil(L);
        return 1;
    }

    char buffer[24];
    snprintf(buffer, sizeof(buffer), "0x%016llX", static_cast<unsigned long long>(owner.m_guid));
    lua_pushstring(L, buffer);
    return 1;
}

class UnitOwnerModule : public Module {
    public:
    const char* Name() const override {
        return "UnitOwner";
    }

    void OnInitializeGlobal() override {
        Lua::RegisterFunction("UnitOwnerGUID", Script_UnitOwnerGUID);
    }
};

Module* GetModule() {
    static UnitOwnerModule module;
    return &module;
}

}
