#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>
#include <random>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "HoT/Spells/RetailVisuals.h"
#include "HoT/Animation/AnimKit.h"
#include "HoT/Animation/UnitAnimKits.h"
#include "HoT/Core/Log.h"
#include "HoT/Core/Modules.h"
#include "HoT/DB/Custom.h"
#include "HoT/DB/ParameterCurve.h"
#include "HoT/DB/Tables.h"
#include "Engine/Source/Model2/Attachment.h"
#include "Engine/Source/Model2/M2Model.h"
#include "Engine/Source/Os/TimeManager.h"
#include "Engine/Source/Tempest/C44Matrix.h"
#include "WoW/Source/DB/DBClient/DBClient.h"
#include "WoW/Source/DB/Rec/SpellRec.h"
#include "WoW/Source/DB/Rec/SpellVisualKitModelAttachRec.h"
#include "WoW/Source/DB/Rec/SpellVisualKitRec.h"
#include "WoW/Source/DB/Rec/SpellVisualRec.h"
#include "WoW/Source/Magic/MagicClient/PendingSpellCastData.h"
#include "WoW/Source/Magic/MagicClient/SpellEnums.h"
#include "WoW/Source/Magic/MagicClient/Spell_C.h"
#include "WoW/Source/Object/ObjectClient/DynamicObject_C.h"
#include "WoW/Source/Object/ObjectClient/Effect_C.h"
#include "WoW/Source/Object/ObjectClient/Missile_C.h"
#include "WoW/Source/Object/ObjectClient/Object_C.h"
#include "WoW/Source/Object/ObjectClient/Player_C.h"
#include "WoW/Source/Object/ObjectClient/Types.h"
#include "WoW/Source/Object/ObjectClient/Unit_C.h"
#include "WoW/Source/ObjectMgrClient/ObjectMgrClient.h"
#include "WoW/Source/WorldClient/FrameTime.h"

namespace HoT::RetailVisuals {

using namespace DB;

enum Event : int32_t {
    EVENT_PRECAST_START = 1,
    EVENT_PRECAST_END = 2,
    EVENT_CAST = 3,
    EVENT_TRAVEL_START = 4,
    EVENT_TRAVEL_END = 5,
    EVENT_IMPACT = 6,
    EVENT_AURA_START = 7,
    EVENT_AURA_END = 8,
    EVENT_AREATRIGGER_START = 9,
    EVENT_AREATRIGGER_END = 10,
    EVENT_CHANNEL_START = 11,
    EVENT_CHANNEL_END = 12,
    EVENT_NEVER = 13,
    EVENT_AREATRIGGER_OCCUPIED_START = 14,
    EVENT_AREATRIGGER_OCCUPIED_END = 15,
    EVENT_AREATRIGGER_EMPTY_START = 16,
    EVENT_AREATRIGGER_EMPTY_END = 17,
    EVENT_COUNT = 25,
};

enum TargetType : int32_t {
    TARGET_CASTER = 1,
    TARGET_TARGET = 2,
    TARGET_DESTINATION = 3,
    TARGET_OTHER_TARGET = 4,
    TARGET_MISSILE_DESTINATION = 5,
};

enum KitEffectType : int32_t {
    KIT_EFFECT_MODEL_ATTACH = 2,
    KIT_EFFECT_SOUND = 5,
    KIT_EFFECT_ANIM = 6,
};

enum Kind : int32_t {
    KIND_CAST,
    KIND_AURA,
    KIND_CHANNEL,
    KIND_AREATRIGGER,
};

enum Phase : uint32_t {
    PHASE_START = 0,
    PHASE_LOOP = 1,
    PHASE_END = 2,
};

static const uint32_t KIT_FLAG_CASTER_MINE = 0x1000;
static const uint32_t KIT_FLAG_TARGET_MINE = 0x2000;
static const uint32_t KIT_FLAG_HIDE_CASTER_MINE = 0x400000;
static const uint32_t KIT_FLAG_GROUP_SCOPE = 0x2000000 | 0x8000;
static const uint32_t KIT_FLAG_LOOP_STAND = 0x20;
static const uint32_t KIT_FLAG1_HIDE_TARGET_MINE = 0x1;
static const uint32_t KIT_FLAG1_USE_DESTINATION = 0x4;
static const uint32_t ATTACH_FLAG_KEEP_VARIATION = 0x1;
static const uint32_t ATTACH_FLAG_SYNC_TO_OWNER = 0x2;
static const uint32_t ATTACH_FLAG_SCALE_TO_AREA_TRIGGER = 0x8;
static const uint32_t ATTACH_FLAG_HIDE_WHEN_KIT_ENDS = 0x20;
static const uint32_t ATTACH_FLAG_STRETCH_TO_END = 0x80;
static const uint32_t ATTACH_FLAG_AREA_WARNING_SCALE = 0x400;
static const float SPELL_MOD_EPSILON = 2.3841858e-7f;
static const int32_t AREA_WARNING_MAX_DEPTH = 10;
static const uint32_t VISUAL_FLAG_FIRE_NOW = 0x4 | 0x10000000;
static const uint32_t MISSILE_FLAG_FOLLOW_GROUND = 0x1;
static const uint32_t MISSILE_FLAG_TARGET_HEIGHT = 0x8;

static const uint32_t MISSILE_RELEASE_TIMEOUT_MS = 2000;
static const uint32_t PRECAST_FAIL_GRACE_MS = 250;
static const uint32_t CAST_LIFETIME_MS = 30000;
static const uint32_t GONE_LIFETIME_MS = 30000;
static const uint32_t AREATRIGGER_LINGER_MS = 3000;

struct AttachEntry {
    SpellVisualKitModelAttachRec m_base;
    RetailSpellVisualKitModelAttachRec m_row;
    uint32_t m_kitFlags;
};

struct SubKit {
    SpellVisualKitRec m_kit;
    std::vector<const AttachEntry*> m_attaches;
    float m_delay;
    float m_delayVariation;
};

struct KitEntry {
    RetailSpellVisualKitRec m_row;
    std::vector<uint32_t> m_subs;
    bool m_hasAnim;
    int32_t m_animKitID;
};

struct MissileEntry {
    SpellVisualRec m_visual;
    RetailSpellVisualMissileRec m_row;
};

struct VisualEntry {
    RetailSpellVisualRec m_row;
    std::vector<RetailSpellVisualEventRec> m_events;
    std::vector<uint32_t> m_missiles;
    bool m_castAnim;
};

struct Data {
    std::deque<AttachEntry> m_attaches;
    std::deque<SubKit> m_subKits;
    std::deque<MissileEntry> m_missiles;
    std::unordered_map<int32_t, KitEntry> m_kits;
    std::unordered_map<int32_t, VisualEntry> m_visuals;
    std::unordered_map<int32_t, std::vector<RetailSpellXSpellVisualRec>> m_spells;
    std::vector<uint64_t> m_spellBits;
    std::unordered_map<uint32_t, float> m_areaScales;
};

struct SubState {
    uint32_t m_at;
    bool m_played;
};

struct Play {
    const RetailSpellVisualEventRec* m_event;
    const KitEntry* m_kit;
    WOWGUID m_owner;
    bool m_atPosition;
    C3Vector m_position;
    WOWGUID m_transport;
    uint32_t m_instance;
    uint32_t m_kitType;
    uint32_t m_startAt;
    uint32_t m_endAt;
    bool m_hasEnd;
    bool m_started;
    bool m_persistent;
    bool m_stopped;
    bool m_follow;
    std::vector<SubState> m_subs;
    AnimKit::AnimKitHandle m_animKit;
};

struct Impact {
    uint32_t m_at;
    WOWGUID m_target;
    bool m_hasPosition;
    C3Vector m_position;
};

struct Context {
    uint32_t m_id;
    Kind m_kind;
    int32_t m_spellId;
    const VisualEntry* m_visual;
    WOWGUID m_caster;
    WOWGUID m_target;
    bool m_hasDest;
    C3Vector m_dest;
    WOWGUID m_destTransport;
    uint32_t m_auraIndex;
    uint32_t m_eventTime[EVENT_COUNT];
    bool m_eventSeen[EVENT_COUNT];
    std::vector<Play> m_plays;
    std::vector<Impact> m_impacts;
    std::unordered_set<int32_t> m_playedOnce;
    bool m_gone;
    uint32_t m_goneAt;
    bool m_waitingForMissiles;
    uint32_t m_missilesCreatedAt;
    uint32_t m_created;
};

static Data* s_data = nullptr;
static std::vector<Data*> s_retired;
static std::unordered_map<uint32_t, Context> s_contexts;
static uint32_t s_nextContext = 1;
static uint32_t s_nextInstance = 1;
static uint32_t s_scopeInstance = 0;
static uint32_t s_scopeCast = 0;
static const SpellVisualRec* s_scopeVisual = nullptr;
static uint32_t s_seed = 0x9E3779B9u;
static std::minstd_rand s_random(0x48615421u);

static uint32_t Now() {
    return OsGetAsyncTimeMs();
}

static bool Reached(uint32_t now, uint32_t at) {
    return static_cast<int32_t>(now - at) >= 0;
}

static int32_t RandomRange(int32_t low, int32_t high) {
    if (high <= low) {
        return low;
    }

    return low + static_cast<int32_t>(s_random() % static_cast<uint32_t>(high - low + 1));
}

static float Signed(uint32_t seed, uint32_t salt) {
    uint32_t value = seed ^ (salt * 0x85EBCA6Bu);
    value ^= value >> 16;
    value *= 0x7FEB352Du;
    value ^= value >> 15;
    value *= 0x846CA68Bu;
    value ^= value >> 16;
    return static_cast<float>(value) * (2.0f / 4294967296.0f) - 1.0f;
}

static bool IsMine(WOWGUID guid) {
    if (!guid.m_guid) {
        return false;
    }

    if (guid == ClntObjMgrGetActivePlayer()) {
        return true;
    }

    CGUnit_C* unit = static_cast<CGUnit_C*>(ClntObjMgrObjectPtr(guid, TYPE_UNIT, __FILE__, __LINE__));
    return unit && unit->GetControllingPlayer() == ClntObjMgrGetActivePlayerObj();
}

static void SetSpellBit(Data* data, int32_t spellId) {
    if (spellId <= 0) {
        return;
    }

    size_t word = static_cast<size_t>(spellId) >> 6;

    if (word >= data->m_spellBits.size()) {
        data->m_spellBits.resize(word + 1, 0);
    }

    data->m_spellBits[word] |= 1ull << (spellId & 63);
}

static uint32_t AddSubKit(Data* data, float delay, float variation) {
    data->m_subKits.emplace_back();
    SubKit& sub = data->m_subKits.back();
    std::memset(static_cast<void*>(&sub.m_kit), 0, sizeof(sub.m_kit));
    sub.m_kit.m_id = SYNTHETIC_ID | static_cast<int32_t>(data->m_subKits.size() - 1);
    sub.m_kit.m_startAnimID = -1;
    sub.m_kit.m_animID = -1;
    sub.m_delay = delay;
    sub.m_delayVariation = variation;
    return static_cast<uint32_t>(data->m_subKits.size() - 1);
}

static void BuildKits(Data* data) {
    std::unordered_map<int32_t, std::vector<const RetailSpellVisualKitEffectRec*>> effects;

    for (int32_t i = 0; i < g_retailSpellVisualKitEffectDB.m_numRecords; i++) {
        const RetailSpellVisualKitEffectRec* rec = g_retailSpellVisualKitEffectDB.GetRecordByIndex(i);

        if (rec) {
            effects[rec->m_parentSpellVisualKitID].push_back(rec);
        }
    }

    for (int32_t i = 0; i < g_retailSpellVisualKitDB.m_numRecords; i++) {
        const RetailSpellVisualKitRec* rec = g_retailSpellVisualKitDB.GetRecordByIndex(i);

        if (!rec) {
            continue;
        }

        KitEntry& kit = data->m_kits[rec->m_id];
        kit.m_row = *rec;
        kit.m_hasAnim = false;
        kit.m_animKitID = 0;

        uint32_t primary = AddSubKit(data, 0.0f, 0.0f);
        kit.m_subs.push_back(primary);
        bool primarySound = false;
        bool primaryAnim = false;
        auto found = effects.find(rec->m_id);

        if (found == effects.end()) {
            continue;
        }

        for (const RetailSpellVisualKitEffectRec* effect : found->second) {
            switch (effect->m_effectType) {
                case KIT_EFFECT_MODEL_ATTACH: {
                    const RetailSpellVisualKitModelAttachRec* row = g_retailSpellVisualKitModelAttachDB.GetRecord(effect->m_effect);

                    if (!row || !g_spellVisualEffectNameDB.GetRecord(row->m_spellVisualEffectNameID)) {
                        break;
                    }

                    data->m_attaches.emplace_back();
                    AttachEntry& attach = data->m_attaches.back();
                    std::memset(static_cast<void*>(&attach.m_base), 0, sizeof(attach.m_base));
                    attach.m_base.m_id = SYNTHETIC_ID | static_cast<int32_t>(data->m_attaches.size() - 1);
                    attach.m_base.m_parentSpellVisualKitID = rec->m_id;
                    attach.m_base.m_spellVisualEffectNameID = row->m_spellVisualEffectNameID;
                    attach.m_base.m_attachmentID = row->m_attachmentID < 0 ? ATTACH_UNITEFFECT_BASE : row->m_attachmentID;
                    attach.m_base.m_offset[0] = row->m_offset[0];
                    attach.m_base.m_offset[1] = row->m_offset[1];
                    attach.m_base.m_offset[2] = row->m_offset[2];
                    attach.m_base.m_yaw = row->m_yaw;
                    attach.m_base.m_pitch = row->m_pitch;
                    attach.m_base.m_roll = row->m_roll;
                    attach.m_row = *row;
                    attach.m_kitFlags = rec->m_flags0;

                    uint32_t target = primary;

                    if (row->m_startDelay > 0.0f || row->m_startDelayVariation > 0.0f) {
                        target = AddSubKit(data, row->m_startDelay, row->m_startDelayVariation);
                        kit.m_subs.push_back(target);
                    }

                    data->m_subKits[target].m_attaches.push_back(&attach);
                    break;
                }

                case KIT_EFFECT_SOUND: {
                    if (effect->m_effect <= 0) {
                        break;
                    }

                    if (!primarySound) {
                        data->m_subKits[primary].m_kit.m_soundID = effect->m_effect;
                        primarySound = true;
                    } else {
                        uint32_t sub = AddSubKit(data, 0.0f, 0.0f);
                        data->m_subKits[sub].m_kit.m_soundID = effect->m_effect;
                        kit.m_subs.push_back(sub);
                    }

                    break;
                }

                case KIT_EFFECT_ANIM: {
                    const RetailSpellVisualAnimRec* anim = g_retailSpellVisualAnimDB.GetRecord(effect->m_effect);

                    if (!anim || primaryAnim || kit.m_animKitID) {
                        break;
                    }

                    // CUnitDisplay plays the AnimKit instead of the two animation ids when the row has one.
                    if (anim->m_animKitID > 0) {
                        kit.m_animKitID = anim->m_animKitID;
                        break;
                    }

                    SpellVisualKitRec& synthetic = data->m_subKits[primary].m_kit;

                    if (anim->m_loopAnimID >= 0) {
                        synthetic.m_startAnimID = anim->m_initialAnimID;
                        synthetic.m_animID = anim->m_loopAnimID;
                    } else {
                        synthetic.m_animID = anim->m_initialAnimID;
                    }

                    primaryAnim = synthetic.m_animID >= 0 || synthetic.m_startAnimID >= 0;
                    kit.m_hasAnim = primaryAnim;
                    break;
                }

                default:
                    break;
            }
        }
    }
}

static void BuildMissiles(Data* data, std::unordered_map<int32_t, std::vector<uint32_t>>& sets) {
    for (int32_t i = 0; i < g_retailSpellVisualMissileDB.m_numRecords; i++) {
        const RetailSpellVisualMissileRec* row = g_retailSpellVisualMissileDB.GetRecordByIndex(i);

        if (!row || !g_spellVisualEffectNameDB.GetRecord(row->m_spellVisualEffectNameID)) {
            continue;
        }

        data->m_missiles.emplace_back();
        MissileEntry& missile = data->m_missiles.back();
        std::memset(static_cast<void*>(&missile.m_visual), 0, sizeof(missile.m_visual));
        missile.m_row = *row;

        SpellVisualRec& visual = missile.m_visual;
        visual.m_id = SYNTHETIC_ID | static_cast<int32_t>(data->m_missiles.size() - 1);
        visual.m_hasMissile = 1;
        visual.m_missileModel = row->m_spellVisualEffectNameID;
        visual.m_missileSound = row->m_soundKitID > 0 ? row->m_soundKitID : 0;
        visual.m_missileAttachment = row->m_attachment;
        visual.m_missileDestinationAttachment = row->m_destinationAttachment;
        visual.m_missileFollowGroundHeight = row->m_followGroundHeight;
        visual.m_missileFollowGroundDropSpeed = row->m_followGroundDropSpeed;
        visual.m_missileFollowGroundApproach = row->m_followGroundApproach;
        visual.m_missileFollowGroundFlags = row->m_flags & (MISSILE_FLAG_FOLLOW_GROUND | MISSILE_FLAG_TARGET_HEIGHT);
        visual.m_missileMotion = row->m_missileMotionID > 0 ? row->m_missileMotionID : 0;
        visual.m_flags = SPELL_VISUAL_FLAG_RAW_ATTACHMENT_IDS;

        for (int32_t axis = 0; axis < 3; axis++) {
            visual.m_missileCastOffset[axis] = row->m_castOffset[axis];
            visual.m_missileImpactOffset[axis] = row->m_impactOffset[axis];
        }

        sets[row->m_spellVisualMissileSetID].push_back(static_cast<uint32_t>(data->m_missiles.size() - 1));
    }
}

static void BuildVisuals(Data* data, const std::unordered_map<int32_t, std::vector<uint32_t>>& sets) {
    for (int32_t i = 0; i < g_retailSpellVisualDB.m_numRecords; i++) {
        const RetailSpellVisualRec* rec = g_retailSpellVisualDB.GetRecordByIndex(i);

        if (!rec) {
            continue;
        }

        VisualEntry& visual = data->m_visuals[rec->m_id];
        visual.m_row = *rec;
        visual.m_castAnim = false;
        auto set = sets.find(rec->m_spellVisualMissileSetID);

        if (rec->m_spellVisualMissileSetID && set != sets.end()) {
            visual.m_missiles = set->second;
        }

        for (uint32_t index : visual.m_missiles) {
            data->m_missiles[index].m_visual.m_flags |= rec->m_flags & 0x4;
        }
    }

    for (int32_t i = 0; i < g_retailSpellVisualEventDB.m_numRecords; i++) {
        const RetailSpellVisualEventRec* rec = g_retailSpellVisualEventDB.GetRecordByIndex(i);

        if (!rec || rec->m_startEvent <= 0 || rec->m_startEvent >= EVENT_COUNT) {
            continue;
        }

        auto visual = data->m_visuals.find(rec->m_spellVisualID);

        if (visual == data->m_visuals.end()) {
            continue;
        }

        visual->second.m_events.push_back(*rec);
        auto kit = data->m_kits.find(rec->m_spellVisualKitID);

        if (rec->m_startEvent == EVENT_CAST && rec->m_targetType == TARGET_CASTER && kit != data->m_kits.end() && (kit->second.m_hasAnim || kit->second.m_animKitID)) {
            visual->second.m_castAnim = true;
        }
    }
}

static void StopAll();

static void Build() {
    StopAll();

    if (s_data) {
        s_retired.push_back(s_data);
    }

    Data* data = new Data();
    std::unordered_map<int32_t, std::vector<uint32_t>> sets;
    BuildKits(data);
    BuildMissiles(data, sets);
    BuildVisuals(data, sets);

    for (int32_t i = 0; i < g_retailSpellXSpellVisualDB.m_numRecords; i++) {
        const RetailSpellXSpellVisualRec* rec = g_retailSpellXSpellVisualDB.GetRecordByIndex(i);

        if (!rec || rec->m_difficultyID != 0 || data->m_visuals.find(rec->m_spellVisualID) == data->m_visuals.end()) {
            continue;
        }

        data->m_spells[rec->m_spellID].push_back(*rec);
        SetSpellBit(data, rec->m_spellID);
    }

    s_data = data;

    if (!data->m_spells.empty()) {
        LOG_INFO << "Retail spell visuals: " << data->m_spells.size() << " spells, " << data->m_visuals.size() << " visuals, " << data->m_kits.size() << " kits, " << data->m_missiles.size() << " missiles";
    }
}

static const KitEntry* FindKit(int32_t id) {
    auto found = s_data->m_kits.find(id);
    return found == s_data->m_kits.end() ? nullptr : &found->second;
}

static const VisualEntry* FindVisual(int32_t id) {
    auto found = s_data->m_visuals.find(id);
    return found == s_data->m_visuals.end() ? nullptr : &found->second;
}

static const VisualEntry* SelectVisual(int32_t spellId, WOWGUID caster) {
    if (!s_data) {
        return nullptr;
    }

    auto found = s_data->m_spells.find(spellId);

    if (found == s_data->m_spells.end()) {
        return nullptr;
    }

    int32_t priority = INT32_MIN;
    uint32_t weight = 0;
    const RetailSpellXSpellVisualRec* picked = nullptr;

    for (const RetailSpellXSpellVisualRec& rec : found->second) {
        if (rec.m_priority < priority) {
            continue;
        }

        if (rec.m_priority > priority) {
            priority = rec.m_priority;
            weight = 0;
            picked = nullptr;
        }

        uint32_t chance = static_cast<uint32_t>(std::max(rec.m_probability, 0.0f) * 1000.0f);

        if (!chance && !picked) {
            picked = &rec;
            continue;
        }

        weight += chance;

        if (chance && s_random() % weight < chance) {
            picked = &rec;
        }
    }

    const VisualEntry* visual = picked ? FindVisual(picked->m_spellVisualID) : nullptr;

    if (!visual) {
        return nullptr;
    }

    CGPlayer_C* player = ClntObjMgrGetActivePlayerObj();
    CGUnit_C* unit = static_cast<CGUnit_C*>(ClntObjMgrObjectPtr(caster, TYPE_UNIT, __FILE__, __LINE__));

    if (visual->m_row.m_hostileSpellVisualID && player && unit && unit != player && unit->UnitReaction(player) < UNIT_REACTION_FRIENDLY) {
        const VisualEntry* hostile = FindVisual(visual->m_row.m_hostileSpellVisualID);
        return hostile ? hostile : visual;
    }

    if (visual->m_row.m_casterSpellVisualID && IsMine(caster)) {
        const VisualEntry* own = FindVisual(visual->m_row.m_casterSpellVisualID);
        return own ? own : visual;
    }

    return visual;
}

static bool PassesKitFilter(const Context& context, const KitEntry& kit, WOWGUID target) {
    uint32_t flags = kit.m_row.m_flags0;

    if (flags & KIT_FLAG_GROUP_SCOPE) {
        return true;
    }

    bool casterMine = IsMine(context.m_caster);
    bool targetMine = IsMine(target);

    if ((flags & KIT_FLAG_CASTER_MINE) && !casterMine) {
        return false;
    }

    if ((flags & KIT_FLAG_TARGET_MINE) && !targetMine) {
        return false;
    }

    if ((flags & KIT_FLAG_HIDE_CASTER_MINE) && casterMine) {
        return false;
    }

    if ((kit.m_row.m_flags1 & KIT_FLAG1_HIDE_TARGET_MINE) && targetMine) {
        return false;
    }

    return true;
}

static bool ObjectPosition(WOWGUID guid, C3Vector& position) {
    CGObject_C* object = ClntObjMgrObjectPtr(guid, TYPE_OBJECT, __FILE__, __LINE__);

    if (!object) {
        return false;
    }

    position = object->GetPosition();
    return true;
}

static void Schedule(Context& context, const RetailSpellVisualEventRec& row, WOWGUID target, const C3Vector* at, uint32_t now) {
    const KitEntry* kit = FindKit(row.m_spellVisualKitID);

    if (!kit) {
        return;
    }

    Play play{};
    play.m_event = &row;
    play.m_kit = kit;
    WOWGUID eventTarget = target.m_guid ? target : context.m_target;
    int32_t targetType = row.m_targetType;

    if (kit->m_row.m_flags1 & KIT_FLAG1_USE_DESTINATION) {
        targetType = TARGET_DESTINATION;
    }

    if (context.m_kind == KIND_AREATRIGGER) {
        eventTarget = context.m_caster;
        play.m_atPosition = true;
        play.m_position = context.m_dest;
        play.m_transport = context.m_destTransport;

        if (!context.m_gone) {
            play.m_owner = context.m_target;
            play.m_follow = true;
        } else if (ClntObjMgrObjectPtr(context.m_caster, TYPE_OBJECT, __FILE__, __LINE__)) {
            play.m_owner = context.m_caster;
        }

        targetType = 0;
    }

    switch (targetType) {
        case 0:
            break;

        case TARGET_CASTER:
            play.m_owner = context.m_caster;
            break;

        case TARGET_TARGET:
            play.m_owner = eventTarget;
            break;

        case TARGET_OTHER_TARGET:
            if (eventTarget == context.m_caster) {
                return;
            }

            play.m_owner = eventTarget;
            break;

        case TARGET_DESTINATION:
        case TARGET_MISSILE_DESTINATION:
            if (at) {
                play.m_atPosition = true;
                play.m_position = *at;
            } else if (context.m_hasDest) {
                play.m_atPosition = true;
                play.m_position = context.m_dest;
                play.m_transport = context.m_destTransport;
            } else if (targetType == TARGET_MISSILE_DESTINATION) {
                play.m_owner = eventTarget;
                break;
            } else if (!ObjectPosition(eventTarget.m_guid ? eventTarget : context.m_caster, play.m_position)) {
                return;
            } else {
                play.m_atPosition = true;
            }

            play.m_owner = ClntObjMgrObjectPtr(context.m_caster, TYPE_OBJECT, __FILE__, __LINE__) ? context.m_caster : eventTarget;
            break;

        default:
            return;
    }

    if (!play.m_owner.m_guid || !PassesKitFilter(context, *kit, eventTarget)) {
        return;
    }

    int32_t startMin = std::max(row.m_startMinOffsetMs, kit->m_row.m_delayMin);
    int32_t startMax = std::max(row.m_startMaxOffsetMs, kit->m_row.m_delayMax);
    play.m_startAt = now + static_cast<uint32_t>(std::max(RandomRange(startMin, startMax), 0));

    int32_t end = row.m_endEvent;
    bool auraPair = row.m_startEvent == EVENT_AURA_START && end == EVENT_AURA_END;
    play.m_persistent = end <= 0 || end >= EVENT_COUNT || end == EVENT_NEVER || end == row.m_startEvent || (context.m_eventSeen[end] && !auraPair);

    if (play.m_atPosition) {
        play.m_kitType = play.m_persistent ? SPELL_VISUAL_KIT_AT_POSITION : SPELL_VISUAL_KIT_MISSILE_TARGETING;
    } else if (play.m_persistent) {
        play.m_kitType = (row.m_startEvent == EVENT_CAST && targetType == TARGET_CASTER) ? SPELL_VISUAL_KIT_CAST : SPELL_VISUAL_KIT_IMPACT;
    } else {
        play.m_kitType = row.m_startEvent == EVENT_PRECAST_START ? SPELL_VISUAL_KIT_PRECAST : SPELL_VISUAL_KIT_STATE;
    }

    play.m_instance = s_nextInstance++;

    if (!s_nextInstance) {
        s_nextInstance = 1;
    }

    context.m_plays.push_back(std::move(play));
}

static bool PerTargetEvent(int32_t event) {
    return event == EVENT_TRAVEL_START || event == EVENT_TRAVEL_END || event == EVENT_IMPACT;
}

static void Fire(Context& context, int32_t event, WOWGUID target = WOWGUID(), const C3Vector* at = nullptr) {
    if (!context.m_visual || event <= 0 || event >= EVENT_COUNT) {
        return;
    }

    uint32_t now = Now();

    for (Play& play : context.m_plays) {
        if (!play.m_persistent && !play.m_hasEnd && play.m_event->m_endEvent == event) {
            play.m_hasEnd = true;
            play.m_endAt = now + static_cast<uint32_t>(std::max(RandomRange(play.m_event->m_endMinOffsetMs, play.m_event->m_endMaxOffsetMs), 0));
        }
    }

    context.m_eventTime[event] = now;
    context.m_eventSeen[event] = true;

    for (const RetailSpellVisualEventRec& row : context.m_visual->m_events) {
        if (row.m_startEvent != event) {
            continue;
        }

        if (PerTargetEvent(event)) {
            bool shared = row.m_targetType == TARGET_CASTER || (row.m_targetType == TARGET_DESTINATION && !at);

            if (shared && !context.m_playedOnce.insert(row.m_id).second) {
                continue;
            }
        }

        Schedule(context, row, target, at, now);
    }
}

static void PlaySub(Context& context, Play& play, const SubKit& sub) {
    CGObject_C* object = ClntObjMgrObjectPtr(play.m_owner, TYPE_OBJECT, __FILE__, __LINE__);

    if (!object) {
        return;
    }

    SpellRec spell;
    bool hasSpell = g_spellDB.GetRecord(context.m_spellId, &spell) != 0;
    PlaySpellVisuaKitData data(hasSpell ? &spell : nullptr, &sub.m_kit, play.m_kitType);
    data.m_someGUID = context.m_caster;

    if (play.m_follow) {
        play.m_position = object->GetRawPosition();
        play.m_transport.m_guid = object->GetTransportGUID();
    }

    if (play.m_atPosition) {
        data.m_position = &play.m_position;
        data.m_transportGUID = play.m_transport;
    }

    InstanceScope scope(play.m_instance);
    object->PlaySpellVisualKit(data);

    if (play.m_follow) {
        for (CEffect* effect = object->m_effectList; effect; effect = effect->m_next) {
            if (effect->m_visualInstance == play.m_instance) {
                effect->m_flags |= CEffect::EFFECT_FOLLOW_SOURCE_POSITION;
            }
        }
    }
}

static void StartPlay(Play& play, uint32_t now) {
    play.m_started = true;
    play.m_subs.reserve(play.m_kit->m_subs.size());

    for (uint32_t index : play.m_kit->m_subs) {
        const SubKit& sub = s_data->m_subKits[index];
        float delay = sub.m_delay + sub.m_delayVariation * Signed(play.m_instance, index);
        play.m_subs.push_back(SubState{ now + static_cast<uint32_t>(std::max(delay, 0.0f) * 1000.0f), false });
    }
}

static void StopEffect(CEffect* effect);

static void StartUnitKit(Play& play) {
    if (play.m_kit->m_animKitID <= 0 || play.m_atPosition) {
        return;
    }

    CGUnit_C* unit = static_cast<CGUnit_C*>(ClntObjMgrObjectPtr(play.m_owner, TYPE_UNIT, __FILE__, __LINE__));

    if (unit) {
        play.m_animKit = AnimKit::UnitPlayAnimKit(unit, play.m_kit->m_animKitID, static_cast<int32_t>(play.m_instance), !play.m_persistent);
    }
}

static void StopPlay(Play& play) {
    play.m_stopped = true;

    if (play.m_animKit.m_instID) {
        AnimKit::UnitStopAnimKit(play.m_owner.m_guid, play.m_animKit);
    }
    CGObject_C* object = ClntObjMgrObjectPtr(play.m_owner, TYPE_OBJECT, __FILE__, __LINE__);

    if (!object) {
        return;
    }

    bool stoppedAnim = false;
    CEffect* effect = object->m_effectList;

    while (effect) {
        CEffect* next = effect->m_next;

        if (effect->m_visualInstance == play.m_instance) {
            stoppedAnim |= !effect->m_model && !(effect->m_flags & CEffect::EFFECT_SOUND_ONLY);
            StopEffect(effect);
        }

        effect = next;
    }

    if ((stoppedAnim || play.m_kit->m_hasAnim) && (object->m_obj->m_type & TYPE_UNIT)) {
        static_cast<CGUnit_C*>(object)->UpdateBaseAnimation(PLAY_NONE, ALL);
    }
}

static bool Settled(const Play& play) {
    if (!play.m_started) {
        return false;
    }

    for (const SubState& sub : play.m_subs) {
        if (!sub.m_played) {
            return false;
        }
    }

    return play.m_persistent || play.m_stopped;
}

static bool HasMissiles(const Context& context) {
    CGUnit_C* caster = static_cast<CGUnit_C*>(ClntObjMgrObjectPtr(context.m_caster, TYPE_UNIT, __FILE__, __LINE__));

    if (caster) {
        for (CMissile* missile = caster->m_missiles; missile; missile = missile->m_next) {
            if (missile->m_retailCast == context.m_id) {
                return true;
            }
        }
    }

    for (CMissile* missile = CMissile::s_inFlightMissileList; missile; missile = missile->m_next) {
        if (missile->m_retailCast == context.m_id && missile->m_progress < 1.0f) {
            return true;
        }
    }

    return false;
}

static void MarkGone(Context& context) {
    if (!context.m_gone) {
        context.m_gone = true;
        context.m_goneAt = Now();
    }
}

static bool Finished(Context& context, uint32_t now) {
    bool expired = (context.m_kind == KIND_CAST && Reached(now, context.m_created + CAST_LIFETIME_MS)) || (context.m_gone && Reached(now, context.m_goneAt + GONE_LIFETIME_MS));

    if (!expired) {
        if (!context.m_gone || !context.m_impacts.empty() || HasMissiles(context)) {
            return false;
        }
    }

    bool settled = true;

    for (Play& play : context.m_plays) {
        if (!play.m_started) {
            if (!expired) {
                settled = false;
                continue;
            }

            play.m_started = true;
            play.m_stopped = true;
            continue;
        }

        if (!play.m_persistent && !play.m_stopped && (!play.m_hasEnd || expired)) {
            StopPlay(play);
        }

        if (!Settled(play) && !expired) {
            settled = false;
        }
    }

    return settled || expired;
}

static void Update() {
    if (s_contexts.empty()) {
        return;
    }

    uint32_t now = Now();

    for (auto it = s_contexts.begin(); it != s_contexts.end();) {
        Context& context = it->second;

        if (context.m_kind == KIND_CAST && !context.m_gone && context.m_eventSeen[EVENT_PRECAST_END] && Reached(now, context.m_eventTime[EVENT_PRECAST_END] + PRECAST_FAIL_GRACE_MS)) {
            MarkGone(context);
        }

        if (context.m_kind == KIND_AREATRIGGER) {
            if (!context.m_gone && !ClntObjMgrObjectPtr(context.m_target, TYPE_DYNAMICOBJECT, __FILE__, __LINE__)) {
                MarkGone(context);
            }
        } else if (context.m_kind != KIND_CAST && !context.m_gone && !ClntObjMgrObjectPtr(context.m_kind == KIND_AURA ? context.m_target : context.m_caster, TYPE_UNIT, __FILE__, __LINE__)) {
            MarkGone(context);
        }

        for (size_t i = 0; i < context.m_impacts.size();) {
            if (Reached(now, context.m_impacts[i].m_at)) {
                Impact impact = context.m_impacts[i];
                context.m_impacts.erase(context.m_impacts.begin() + i);
                const C3Vector* at = impact.m_hasPosition ? &impact.m_position : nullptr;
                Fire(context, EVENT_TRAVEL_END, impact.m_target, at);
                Fire(context, EVENT_IMPACT, impact.m_target, at);
            } else {
                i++;
            }
        }

        if (context.m_waitingForMissiles && Reached(now, context.m_missilesCreatedAt + MISSILE_RELEASE_TIMEOUT_MS)) {
            context.m_waitingForMissiles = false;
            CGUnit_C* caster = static_cast<CGUnit_C*>(ClntObjMgrObjectPtr(context.m_caster, TYPE_UNIT, __FILE__, __LINE__));

            if (caster && caster->m_missiles) {
                caster->ReleaseMissiles();
            }
        }

        for (size_t i = 0; i < context.m_plays.size(); i++) {
            Play& play = context.m_plays[i];

            if (!play.m_started) {
                if (!Reached(now, play.m_startAt)) {
                    continue;
                }

                StartPlay(play, now);
            }

            for (size_t s = 0; s < play.m_subs.size(); s++) {
                if (!play.m_subs[s].m_played && !play.m_stopped && Reached(now, play.m_subs[s].m_at)) {
                    play.m_subs[s].m_played = true;
                    PlaySub(context, context.m_plays[i], s_data->m_subKits[play.m_kit->m_subs[s]]);

                    if (s == 0) {
                        StartUnitKit(context.m_plays[i]);
                    }
                }
            }

            Play& current = context.m_plays[i];

            if (current.m_stopped) {
                for (SubState& sub : current.m_subs) {
                    sub.m_played = true;
                }
            } else if (!current.m_persistent && current.m_hasEnd && Reached(now, current.m_endAt)) {
                StopPlay(current);
            }
        }

        if (Finished(context, now)) {
            it = s_contexts.erase(it);
        } else {
            ++it;
        }
    }
}

static void StopAll() {
    for (auto& entry : s_contexts) {
        for (Play& play : entry.second.m_plays) {
            if (play.m_started && !play.m_persistent && !play.m_stopped) {
                StopPlay(play);
            }
        }
    }

    s_contexts.clear();
}

static Context& CreateContext(Kind kind, int32_t spellId, const VisualEntry* visual, WOWGUID caster) {
    uint32_t id = s_nextContext++;

    if (!s_nextContext) {
        s_nextContext = 1;
    }

    Context& context = s_contexts[id];
    context = Context();
    context.m_id = id;
    context.m_kind = kind;
    context.m_spellId = spellId;
    context.m_visual = visual;
    context.m_caster = caster;
    context.m_created = Now();
    return context;
}

static Context* FindContext(Kind kind, WOWGUID unit, int32_t spellId, uint32_t auraIndex, bool open) {
    Context* best = nullptr;

    for (auto& entry : s_contexts) {
        Context& context = entry.second;

        if (context.m_kind != kind) {
            continue;
        }

        if (kind == KIND_AURA || kind == KIND_AREATRIGGER) {
            if (context.m_target != unit || context.m_auraIndex != auraIndex || (open && context.m_gone)) {
                continue;
            }
        } else if (context.m_caster != unit || context.m_spellId != spellId || (open && context.m_gone)) {
            continue;
        }

        if (!best || context.m_id > best->m_id) {
            best = &context;
        }
    }

    return best;
}

static Context* FindContext(uint32_t id) {
    auto found = s_contexts.find(id);
    return found == s_contexts.end() ? nullptr : &found->second;
}

static void SetTargets(Context& context, const PendingSpellCastData* data) {
    if (data->m_objectTarget.m_guid) {
        context.m_target = data->m_objectTarget;
    }

    if (data->m_targetFlags & TARGET_FLAG_DEST_LOCATION) {
        context.m_hasDest = true;
        context.m_dest = data->m_destPos;
        context.m_destTransport = data->m_destTarget;
    }
}

bool HasVisual(int32_t spellId) {
    if (!s_data || spellId <= 0) {
        return false;
    }

    size_t word = static_cast<size_t>(spellId) >> 6;
    return word < s_data->m_spellBits.size() && (s_data->m_spellBits[word] >> (spellId & 63) & 1);
}

void HideStockVisual(SpellRec* rec) {
    if (HasVisual(rec->m_id)) {
        rec->m_spellVisualID[0] = 0;
        rec->m_spellVisualID[1] = 0;
    }
}

bool IsRetailKit(uint32_t kitId) {
    return (kitId & SYNTHETIC_ID) && s_data && (kitId & ~SYNTHETIC_ID) < s_data->m_subKits.size();
}

uint32_t GetAttachCount(uint32_t kitId) {
    return IsRetailKit(kitId) ? static_cast<uint32_t>(s_data->m_subKits[kitId & ~SYNTHETIC_ID].m_attaches.size()) : 0;
}

const SpellVisualKitModelAttachRec* GetAttach(uint32_t kitId, uint32_t index) {
    if (!IsRetailKit(kitId)) {
        return nullptr;
    }

    const SubKit& sub = s_data->m_subKits[kitId & ~SYNTHETIC_ID];
    return index < sub.m_attaches.size() ? &sub.m_attaches[index]->m_base : nullptr;
}

bool IsRetailAttach(const SpellVisualKitModelAttachRec* attach) {
    return attach && (attach->m_id & SYNTHETIC_ID);
}

static const AttachEntry* AsEntry(const SpellVisualKitModelAttachRec* attach) {
    return IsRetailAttach(attach) ? reinterpret_cast<const AttachEntry*>(attach) : nullptr;
}

bool ScalesToAreaTrigger(const SpellVisualKitModelAttachRec* attach) {
    const AttachEntry* entry = AsEntry(attach);
    return entry && (entry->m_row.m_flags & ATTACH_FLAG_SCALE_TO_AREA_TRIGGER);
}

// SpellGetAreaWarningRadius: the first effect radius of the spell, following triggered missiles.
static float AreaWarningRadius(uint32_t spellId, int32_t depth) {
    SpellRec spell;

    if (depth > AREA_WARNING_MAX_DEPTH || !g_spellDB.GetRecord(spellId, &spell)) {
        return 0.0f;
    }

    for (int32_t index = 0; index < NUM_SPELL_EFFECTS; index++) {
        if (!spell.m_effect[index]) {
            continue;
        }

        if (spell.m_effect[index] == SPELL_EFFECT_TRIGGER_MISSILE || spell.m_effect[index] == SPELL_EFFECT_TRIGGER_MISSILE_SPELL_WITH_VALUE) {
            float radius = AreaWarningRadius(static_cast<uint32_t>(spell.m_effectTriggerSpell[index]), depth + 1);

            if (std::fabs(radius) >= SPELL_MOD_EPSILON) {
                return radius;
            }
        }

        const SpellRadiusRec* record = g_spellRadiusDB.GetRecord(spell.m_effectRadiusIndex[index]);

        if (record && std::fabs(record->m_radius) >= SPELL_MOD_EPSILON) {
            return record->m_radius;
        }
    }

    return 0.0f;
}

// ObjectAttachedModelAreaScale: flag 0x400 sizes the model to the spell radius through GlobalCurve 26.
static float AreaScale(const RetailSpellVisualKitModelAttachRec& row, uint32_t spellId) {
    if (!(row.m_flags & ATTACH_FLAG_AREA_WARNING_SCALE)) {
        return 0.0f;
    }

    auto found = s_data->m_areaScales.find(spellId);

    if (found != s_data->m_areaScales.end()) {
        return found->second;
    }

    float scale = 0.0f;
    float radius = AreaWarningRadius(spellId, 0);

    if (std::fabs(radius) >= SPELL_MOD_EPSILON) {
        int32_t curve = ParameterCurve::GlobalCurve(ParameterCurve::GLOBAL_CURVE_AREA_WARNING_MODEL_SCALE);
        scale = curve ? ParameterCurve::Evaluate(curve, radius) : 0.0f;
    }

    s_data->m_areaScales.emplace(spellId, scale);
    return scale;
}

void ApplyAttach(const SpellVisualKitModelAttachRec* attach, uint32_t seed, uint32_t spellId, C44Matrix& matrix, float facing) {
    const AttachEntry* entry = AsEntry(attach);

    if (!entry) {
        CEffect::ApplyModelAttachRecToMatrix(attach, matrix, facing);
        return;
    }

    const RetailSpellVisualKitModelAttachRec& row = entry->m_row;
    SpellVisualKitModelAttachRec varied = entry->m_base;

    for (int32_t axis = 0; axis < 3; axis++) {
        varied.m_offset[axis] = row.m_offset[axis] + row.m_offsetVariation[axis] * Signed(seed, 1 + axis);
    }

    varied.m_yaw = row.m_yaw + row.m_yawVariation * Signed(seed, 4);
    varied.m_pitch = row.m_pitch + row.m_pitchVariation * Signed(seed, 5);
    varied.m_roll = row.m_roll + row.m_rollVariation * Signed(seed, 6);
    CEffect::ApplyModelAttachRecToMatrix(&varied, matrix, facing);

    float scale = AreaScale(row, spellId);

    if (std::fabs(scale) >= 0.001f) {
        scale = std::max(scale, 0.001f);
    } else {
        scale = row.m_scale + row.m_scaleVariation * Signed(seed, 7);

        if (scale <= 0.0f) {
            scale = row.m_scale > 0.0f ? 0.001f : 1.0f;
        }
    }

    if (scale != 1.0f) {
        C3Vector translation(matrix.d0, matrix.d1, matrix.d2);
        matrix.Scale(scale);
        matrix.d0 = translation.x;
        matrix.d1 = translation.y;
        matrix.d2 = translation.z;
    }
}

InstanceScope::InstanceScope(uint32_t instance) : m_previous(s_scopeInstance) {
    s_scopeInstance = instance;
}

InstanceScope::~InstanceScope() {
    s_scopeInstance = this->m_previous;
}

uint32_t CurrentInstance() {
    return s_scopeInstance;
}

uint32_t NewSeed() {
    s_seed = s_seed * 1664525u + 1013904223u;
    return s_seed;
}

static void PlaySequence(CEffect* effect, uint32_t phase, uint32_t sequence, uint32_t variation = 0xFFFFFFFF, float speed = 1.0f);

struct EffectKit {
    AnimKit::CAnimKitManager* m_manager;
    AnimKit::AnimKitHandle m_handle;
    bool m_stopping;
};

static std::unordered_map<CEffect*, EffectKit> s_effectKits;
static std::unordered_map<CEffect*, bool> s_syncedEffects;
static std::unordered_set<CEffect*> s_finishedEffects;

static void HideModel(CM2Model* model) {
    if (model->m_attachParent) {
        model->m_fFlags &= ~(0x80u | M2_ATTACHED_PARTICLES_ENABLED);
    } else {
        model->m_fFlags &= ~(static_cast<uint32_t>(M2_DRAW_ENABLED) | M2_PARTICLES_ENABLED);
    }
}

// ObjectAttachedModelAnimKitFinished. A one shot or stopping effect is done, otherwise flag 0x20 hides the
// model. Retail keeps it when the effect name dissolves, 3.3.5 effect names have no dissolve.
static void EffectKitFinished(AnimKit::CAnimKitInst** inst, void* data) {
    (void)inst;
    CEffect* effect = reinterpret_cast<CEffect*>(static_cast<uintptr_t>(static_cast<const uint64_t*>(data)[0]));
    auto found = s_effectKits.find(effect);

    if (found == s_effectKits.end()) {
        return;
    }

    found->second.m_handle = AnimKit::AnimKitHandle();
    const AttachEntry* entry = AsEntry(effect->m_attachRec);

    if (found->second.m_stopping || (effect->m_flags & CEffect::EFFECT_CALLBACK_LIFETIME)) {
        s_finishedEffects.insert(effect);
    } else if (entry && (entry->m_row.m_flags & ATTACH_FLAG_HIDE_WHEN_KIT_ENDS) && effect->m_model) {
        HideModel(effect->m_model);
    }
}

// ObjectAttachedModelInitAnimKitManager and PlayAnimKit: the attach AnimKit drives the effect model.
static bool StartEffectKit(CEffect* effect, const AttachEntry* entry, CM2Model* model) {
    if (entry->m_row.m_animKitID <= 0) {
        return false;
    }

    if (s_effectKits.count(effect)) {
        return true;
    }

    AnimKit::CAnimKitManager* manager = AnimKit::AnimKitManagerCreate();
    AnimKit::AnimKitModelOptions options;
    options.m_hookSequences = 1;
    AnimKit::AnimKitManagerSetModel(manager, model, &options);
    AnimKit::AnimKitParams params;
    params.m_instanceID = static_cast<int32_t>(effect->m_visualInstance);
    AnimKit::AnimKitHandle handle = AnimKit::AnimKitManagerPlay(manager, entry->m_row.m_animKitID, 0xFFFF, &params);

    if (!handle.m_instID) {
        AnimKit::AnimKitManagerDelete(manager);
        return false;
    }

    uint64_t data[2] = { static_cast<uint64_t>(reinterpret_cast<uintptr_t>(effect)), 0 };
    AnimKit::AnimKitManagerSetCallbackRef(manager, &handle, &EffectKitFinished, data);

    // A one shot effect lets go of its kit so looping segments wind down and the kit finishes.
    if (effect->m_flags & CEffect::EFFECT_CALLBACK_LIFETIME) {
        AnimKit::AnimKitManagerRelease(manager, &handle);
    }

    s_effectKits[effect] = EffectKit{ manager, handle, false };
    effect->m_visualPhase = PHASE_LOOP;
    AnimKit::AnimKitManagerProcessDeferred(manager);
    return true;
}

// ObjectAttachedModelStopAnimKit: the kit's OneShotStopAnimKit plays out before the effect goes.
static bool StopEffectKit(CEffect* effect) {
    auto found = s_effectKits.find(effect);

    if (found == s_effectKits.end()) {
        return false;
    }

    EffectKit& kit = found->second;
    effect->m_visualPhase = PHASE_END;
    kit.m_stopping = true;
    uint64_t none[2] = { 0, 0 };
    AnimKit::AnimKitManagerSetCallbackRef(kit.m_manager, &kit.m_handle, nullptr, none);
    AnimKit::CAnimKitInst* inst = AnimKit::AnimKitManagerFindInst(kit.m_manager, &kit.m_handle);
    AnimKit::AnimKitHandle next;

    if (inst) {
        AnimKit::AnimKitInstStop(inst, 1, &next);
    }

    if (next.m_instID) {
        uint64_t data[2] = { static_cast<uint64_t>(reinterpret_cast<uintptr_t>(effect)), 0 };
        AnimKit::AnimKitManagerSetCallbackRef(kit.m_manager, &next, &EffectKitFinished, data);
        kit.m_handle = next;
    } else {
        effect->MoveToDestroyList();
    }

    return true;
}

// Flag 0x2: the model copies the owner unit's pose every frame, retail AnimKitManagerSyncModel.
static void SyncEffects() {
    for (auto& pair : s_syncedEffects) {
        CEffect* effect = pair.first;

        if (!effect->m_model || (effect->m_flags & CEffect::EFFECT_DESTROY_PENDING)) {
            continue;
        }

        CGUnit_C* owner = static_cast<CGUnit_C*>(ClntObjMgrObjectPtr(effect->m_sourceGuid, TYPE_UNIT, __FILE__, __LINE__));
        AnimKit::CAnimKitManager* manager = AnimKit::UnitAnimKitManager(owner, true);

        if (manager && AnimKit::AnimKitManagerSyncModel(manager, effect->m_model, manager, pair.second)) {
            pair.second = true;
        }
    }
}

static void FinishEffects() {
    if (s_finishedEffects.empty()) {
        return;
    }

    std::vector<CEffect*> finished(s_finishedEffects.begin(), s_finishedEffects.end());
    s_finishedEffects.clear();

    for (CEffect* effect : finished) {
        if (!(effect->m_flags & CEffect::EFFECT_DESTROY_PENDING)) {
            effect->MoveToDestroyList();
        }
    }
}

void OnEffectDestroyed(CEffect* effect) {
    s_syncedEffects.erase(effect);
    s_finishedEffects.erase(effect);
    auto found = s_effectKits.find(effect);

    if (found == s_effectKits.end()) {
        return;
    }

    EffectKit kit = found->second;
    s_effectKits.erase(found);
    uint64_t none[2] = { 0, 0 };
    AnimKit::AnimKitManagerSetCallbackRef(kit.m_manager, &kit.m_handle, nullptr, none);
    AnimKit::AnimKitManagerDelete(kit.m_manager);
}

bool SkipsWoundAnim(const SpellVisualKitModelAttachRec* attach) {
    const AttachEntry* entry = AsEntry(attach);
    return entry && (entry->m_row.m_flags & ATTACH_FLAG_SYNC_TO_OWNER);
}

static void SequenceHandler(CM2Model* model, uint32_t boneId, uint32_t sequenceId, int32_t interrupted, uint32_t time, uint64_t param);

static bool HasSequence(CEffect* effect, int32_t sequence) {
    return sequence >= 0 && effect->m_model && effect->m_model->HasSequence(static_cast<uint32_t>(sequence));
}

static int32_t LoopSequence(CEffect* effect, const AttachEntry* entry) {
    if (HasSequence(effect, entry->m_row.m_animID)) {
        return entry->m_row.m_animID;
    }

    if (!(entry->m_kitFlags & KIT_FLAG_LOOP_STAND) && HasSequence(effect, ANIM_EFFECT_HOLD)) {
        return ANIM_EFFECT_HOLD;
    }

    return ANIM_EFFECT_STAND;
}

static void PlaySequence(CEffect* effect, uint32_t phase, uint32_t sequence, uint32_t variation, float speed) {
    effect->m_visualPhase = phase;
    effect->m_model->SetSequenceCallback(reinterpret_cast<void*>(&SequenceHandler), reinterpret_cast<uintptr_t>(effect));
    effect->m_model->SetBoneSequence(0xFFFFFFFF, sequence, variation, 0, speed, 1, 1);
}

// Flag 0x1: the loop keeps the variation the start anim played, when the loop anim has it.
static int32_t KeptVariation(CEffect* effect, const AttachEntry* entry, uint32_t boneId, uint32_t loop) {
    M2BoneSequenceInfo info;

    if (!entry || !(entry->m_row.m_flags & ATTACH_FLAG_KEEP_VARIATION) || !effect->m_model->GetBoneSequenceInfo(boneId, info)) {
        return -1;
    }

    uint32_t count = effect->m_model->FindSequenceVariationCount(effect->m_model->m_shared->m_data, loop);
    return info.m_variationIndex < count ? static_cast<int32_t>(info.m_variationIndex) : -1;
}

static void PlayEnd(CEffect* effect, const AttachEntry* entry) {
    if (entry && HasSequence(effect, entry->m_row.m_endAnimID)) {
        PlaySequence(effect, PHASE_END, static_cast<uint32_t>(entry->m_row.m_endAnimID));
    } else if (HasSequence(effect, ANIM_EFFECT_DECAY)) {
        PlaySequence(effect, PHASE_END, ANIM_EFFECT_DECAY);
    } else {
        effect->MoveToDestroyList();
    }
}

static void SequenceHandler(CM2Model* model, uint32_t boneId, uint32_t sequenceId, int32_t interrupted, uint32_t time, uint64_t param) {
    CEffect* effect = reinterpret_cast<CEffect*>(static_cast<uintptr_t>(param));

    if (interrupted || !effect || !effect->m_model) {
        return;
    }

    const AttachEntry* entry = AsEntry(effect->m_attachRec);

    switch (effect->m_visualPhase) {
        case PHASE_START: {
            uint32_t loop = static_cast<uint32_t>(entry ? LoopSequence(effect, entry) : ANIM_EFFECT_STAND);
            effect->m_visualVariation = KeptVariation(effect, entry, boneId, loop);
            PlaySequence(effect, PHASE_LOOP, loop, static_cast<uint32_t>(effect->m_visualVariation));
            break;
        }

        case PHASE_LOOP:
            if (effect->m_flags & CEffect::EFFECT_CALLBACK_LIFETIME) {
                PlayEnd(effect, entry);
            } else {
                PlaySequence(effect, PHASE_LOOP, sequenceId, static_cast<uint32_t>(effect->m_visualVariation));
            }

            break;

        default:
            effect->MoveToDestroyList();
            break;
    }
}

static const Play* FindPlay(uint32_t instance, const Context** owner) {
    for (const auto& pair : s_contexts) {
        for (const Play& play : pair.second.m_plays) {
            if (play.m_instance == instance) {
                *owner = &pair.second;
                return &play;
            }
        }
    }

    return nullptr;
}

// ClientSpellCastGetEventTime for the end of a play: the time its end event fires, on the Now() clock.
static bool PredictEnd(const Context& context, const Play& play, uint32_t& at) {
    if (play.m_hasEnd) {
        at = play.m_endAt;
        return true;
    }

    CGUnit_C* caster = static_cast<CGUnit_C*>(ClntObjMgrObjectPtr(context.m_caster, TYPE_UNIT, __FILE__, __LINE__));

    if (!caster) {
        return false;
    }

    switch (play.m_event->m_endEvent) {
        case EVENT_PRECAST_END:
        case EVENT_CAST:
            if (caster->m_castingSpellId != static_cast<uint32_t>(context.m_spellId) || !caster->m_castEndTime) {
                return false;
            }

            at = Now() + static_cast<uint32_t>(static_cast<int32_t>(caster->m_castEndTime - FrameTime::s_curTimeMs));
            return true;

        case EVENT_CHANNEL_END:
            if (caster->m_channelSpellId != static_cast<uint32_t>(context.m_spellId) || !caster->m_channelEndTime) {
                return false;
            }

            at = caster->m_channelEndTime;
            return true;

        default:
            return false;
    }
}

// Flag 0x80: the start anim plays variation 0, stretched so it ends when the play ends. Retail
// divides by a garbage span when the end is unknown, we play it at normal speed instead.
static bool StretchToEnd(CEffect* effect, const AttachEntry* entry, uint32_t anim, float& speed) {
    const Context* context = nullptr;
    const Play* play = (entry->m_row.m_flags & ATTACH_FLAG_STRETCH_TO_END) ? FindPlay(effect->m_visualInstance, &context) : nullptr;
    uint32_t end = 0;

    if (!play) {
        return false;
    }

    speed = 1.0f;

    if (PredictEnd(*context, *play, end)) {
        int32_t span = static_cast<int32_t>(end - Now());
        M2SequenceInfo info;
        effect->m_model->GetSequenceInfo(anim, 0, info);

        if (span > 0 && info.m_duration) {
            speed = static_cast<float>(info.m_duration) / static_cast<float>(span);
        }
    }

    return true;
}

static void PlayStart(CEffect* effect, const AttachEntry* entry, uint32_t anim) {
    float speed = 1.0f;

    if (StretchToEnd(effect, entry, anim, speed)) {
        PlaySequence(effect, PHASE_START, anim, 0, speed);
    } else {
        PlaySequence(effect, PHASE_START, anim);
    }
}

bool OnEffectModelLoaded(CEffect* effect, CM2Model* model) {
    const AttachEntry* entry = AsEntry(effect->m_attachRec);

    if (!entry || !effect->m_visualInstance) {
        return false;
    }

    if (StartEffectKit(effect, entry, model)) {
        return true;
    }

    // ObjectAttachedModelSetSequenceCallback: a synced model takes no sequence callback, the owner's pose drives it.
    if (entry->m_row.m_flags & ATTACH_FLAG_SYNC_TO_OWNER) {
        s_syncedEffects.emplace(effect, false);
        effect->m_visualPhase = PHASE_LOOP;
        model->SetSequenceCallback(nullptr, 0);
        return true;
    }

    if (HasSequence(effect, entry->m_row.m_startAnimID)) {
        PlayStart(effect, entry, static_cast<uint32_t>(entry->m_row.m_startAnimID));
    } else if (HasSequence(effect, ANIM_BIRTH)) {
        PlayStart(effect, entry, ANIM_BIRTH);
    } else {
        PlaySequence(effect, PHASE_LOOP, static_cast<uint32_t>(LoopSequence(effect, entry)));
    }

    return true;
}

static void StopEffect(CEffect* effect) {
    if (effect->m_visualPhase == PHASE_END && effect->m_model) {
        return;
    }

    if (StopEffectKit(effect)) {
        return;
    }

    if (s_syncedEffects.count(effect)) {
        effect->MoveToDestroyList();
        return;
    }

    const AttachEntry* entry = AsEntry(effect->m_attachRec);

    if (entry && effect->m_model && effect->m_model->IsLoaded(0, 0)) {
        PlayEnd(effect, entry);
    } else {
        effect->MoveToDestroyList();
    }
}

CastScope::CastScope(uint32_t cast, const SpellVisualRec* visual) : m_previousCast(s_scopeCast), m_previousVisual(s_scopeVisual) {
    s_scopeCast = cast;
    s_scopeVisual = visual;
}

CastScope::~CastScope() {
    s_scopeCast = this->m_previousCast;
    s_scopeVisual = this->m_previousVisual;
}

void TagMissile(CMissile* missile) {
    if (s_scopeCast && !missile->m_retailCast) {
        missile->m_retailCast = s_scopeCast;
        missile->m_retailVisual = s_scopeVisual;
    }
}

const SpellVisualRec* MissileMotionVisual(const SpellVisualRec* visual, const SpellVisualRec* spellVisual) {
    return visual && (visual->m_id & SYNTHETIC_ID) ? visual : spellVisual;
}

void OnPrecastStart(CGUnit_C* unit, const PendingSpellCastData* data, const SpellRec* spell) {
    if (!unit || !HasVisual(spell->m_id)) {
        return;
    }

    WOWGUID caster = unit->m_obj->m_guid;
    Context* previous = FindContext(KIND_CAST, caster, spell->m_id, 0, true);

    if (previous && !previous->m_eventSeen[EVENT_PRECAST_END]) {
        return;
    }

    const VisualEntry* visual = SelectVisual(spell->m_id, caster);

    if (!visual) {
        return;
    }

    if (previous) {
        MarkGone(*previous);
    }

    Context& context = CreateContext(KIND_CAST, spell->m_id, visual, caster);
    SetTargets(context, data);
    Fire(context, EVENT_PRECAST_START);

    for (const Play& play : context.m_plays) {
        if (play.m_event->m_startEvent == EVENT_PRECAST_START && play.m_kit->m_hasAnim && play.m_owner == caster) {
            unit->SetCastingAnim(true);
            break;
        }
    }
}

void OnPrecastEnd(CGUnit_C* unit, int32_t spellId) {
    if (!unit || !HasVisual(spellId)) {
        return;
    }

    Context* context = FindContext(KIND_CAST, unit->m_obj->m_guid, spellId, 0, true);

    if (context && !context->m_eventSeen[EVENT_PRECAST_END]) {
        Fire(*context, EVENT_PRECAST_END);
    }
}

uint32_t OnSpellGo(CGUnit_C* unit, const SpellRec* spell, const PendingSpellCastData* data, const TSStackArray<WOWGUID>& hits, const TSStackArray<SpellCastTargetPoint>& points) {
    if (!unit || !HasVisual(spell->m_id)) {
        return 0;
    }

    WOWGUID caster = unit->m_obj->m_guid;
    Context* context = FindContext(KIND_CAST, caster, spell->m_id, 0, true);

    if (!context) {
        const VisualEntry* visual = SelectVisual(spell->m_id, caster);

        if (!visual) {
            return 0;
        }

        context = &CreateContext(KIND_CAST, spell->m_id, visual, caster);
    }

    MarkGone(*context);
    SetTargets(*context, data);

    if (!context->m_target.m_guid && hits.m_count) {
        context->m_target = hits.m_data[0];
    }

    if (!context->m_eventSeen[EVENT_PRECAST_END] && context->m_eventSeen[EVENT_PRECAST_START]) {
        Fire(*context, EVENT_PRECAST_END);
    }

    Fire(*context, EVENT_CAST);

    bool missiles = spell->m_speed > 0.0f && !context->m_visual->m_missiles.empty();

    if (missiles) {
        return context->m_id;
    }

    uint32_t now = Now();
    C3Vector origin = unit->GetPosition();

    auto arrival = [&](const C3Vector& position) -> uint32_t {
        if (spell->m_speed <= 0.0f) {
            return now;
        }

        float dx = position.x - origin.x;
        float dy = position.y - origin.y;
        float dz = position.z - origin.z;
        return now + static_cast<uint32_t>(sqrtf(dx * dx + dy * dy + dz * dz) / spell->m_speed * 1000.0f);
    };

    for (uint32_t i = 0; i < hits.m_count; i++) {
        C3Vector position = origin;
        ObjectPosition(hits.m_data[i], position);
        context->m_impacts.push_back(Impact{ arrival(position), hits.m_data[i], false, C3Vector() });
    }

    if (context->m_hasDest) {
        context->m_impacts.push_back(Impact{ arrival(context->m_dest), WOWGUID(), true, context->m_dest });
    }

    for (uint32_t i = 0; i < points.m_count; i++) {
        context->m_impacts.push_back(Impact{ arrival(points.m_data[i].m_position), WOWGUID(), true, points.m_data[i].m_position });
    }

    if (spell->m_speed <= 0.0f) {
        std::vector<Impact> now_impacts;
        now_impacts.swap(context->m_impacts);

        for (const Impact& impact : now_impacts) {
            const C3Vector* at = impact.m_hasPosition ? &impact.m_position : nullptr;
            Fire(*context, EVENT_TRAVEL_END, impact.m_target, at);
            Fire(*context, EVENT_IMPACT, impact.m_target, at);
        }
    }

    return context->m_id;
}

uint32_t GetMissileCount(uint32_t cast) {
    Context* context = FindContext(cast);
    return context && context->m_visual ? static_cast<uint32_t>(context->m_visual->m_missiles.size()) : 0;
}

const SpellVisualRec* GetMissile(uint32_t cast, uint32_t index) {
    Context* context = FindContext(cast);

    if (!context || !context->m_visual || index >= context->m_visual->m_missiles.size()) {
        return nullptr;
    }

    return &s_data->m_missiles[context->m_visual->m_missiles[index]].m_visual;
}

void OnMissilesCreated(uint32_t cast, CGUnit_C* unit) {
    Context* context = FindContext(cast);

    if (!context || !unit || !unit->m_missiles) {
        return;
    }

    if (!context->m_visual->m_castAnim || (context->m_visual->m_row.m_flags & VISUAL_FLAG_FIRE_NOW)) {
        unit->ReleaseMissiles();
        return;
    }

    context->m_waitingForMissiles = true;
    context->m_missilesCreatedAt = Now();
}

void OnMissileFired(CMissile* missile) {
    Context* context = FindContext(missile->m_retailCast);

    if (!context || missile->m_missileIndex) {
        return;
    }

    if (missile->m_targetGuid.m_guid) {
        Fire(*context, EVENT_TRAVEL_START, missile->m_targetGuid);
    } else {
        Fire(*context, EVENT_TRAVEL_START, WOWGUID(), &missile->m_impactPos);
    }
}

void OnMissileArrived(CMissile* missile, CGUnit_C* target) {
    Context* context = FindContext(missile->m_retailCast);

    if (!context || missile->m_missileIndex) {
        return;
    }

    WOWGUID guid = target ? target->m_obj->m_guid : WOWGUID();
    const C3Vector* at = target ? nullptr : &missile->m_impactPos;
    Fire(*context, EVENT_TRAVEL_END, guid, at);

    if (!target || missile->IsHit()) {
        Fire(*context, EVENT_IMPACT, guid, at);
    }
}

void OnAuraApplied(CGUnit_C* unit, uint32_t index, const SpellRec* spell, WOWGUID creator) {
    if (!unit || !spell || !HasVisual(spell->m_id)) {
        return;
    }

    WOWGUID guid = unit->m_obj->m_guid;
    Context* previous = FindContext(KIND_AURA, guid, 0, index, true);

    if (previous) {
        if (previous->m_spellId == spell->m_id) {
            return;
        }

        MarkGone(*previous);
        Fire(*previous, EVENT_AURA_END);
    }

    WOWGUID caster = creator.m_guid ? creator : guid;
    const VisualEntry* visual = SelectVisual(spell->m_id, caster);

    if (!visual) {
        return;
    }

    Context& context = CreateContext(KIND_AURA, spell->m_id, visual, caster);
    context.m_target = guid;
    context.m_auraIndex = index;
    Fire(context, EVENT_AURA_START);
}

void OnAuraRemoved(CGUnit_C* unit, uint32_t index, int32_t spellId) {
    if (!unit || !HasVisual(spellId)) {
        return;
    }

    Context* context = FindContext(KIND_AURA, unit->m_obj->m_guid, 0, index, true);

    if (context && context->m_spellId == spellId) {
        MarkGone(*context);
        Fire(*context, EVENT_AURA_END);
    }
}

void OnChannelStart(CGUnit_C* unit, const SpellRec* spell) {
    if (!unit || !spell || !HasVisual(spell->m_id)) {
        return;
    }

    WOWGUID guid = unit->m_obj->m_guid;

    if (FindContext(KIND_CHANNEL, guid, spell->m_id, 0, true)) {
        return;
    }

    const VisualEntry* visual = SelectVisual(spell->m_id, guid);

    if (!visual) {
        return;
    }

    Context& context = CreateContext(KIND_CHANNEL, spell->m_id, visual, guid);
    context.m_target = unit->m_unit->m_unitFieldChannelObject;
    Fire(context, EVENT_CHANNEL_START);
}

void OnChannelEnd(CGUnit_C* unit, int32_t spellId) {
    if (!unit || !HasVisual(spellId)) {
        return;
    }

    Context* context = FindContext(KIND_CHANNEL, unit->m_obj->m_guid, spellId, 0, true);

    if (context) {
        MarkGone(*context);
        Fire(*context, EVENT_CHANNEL_END);
    }
}

bool GetKitAnim(CGUnit_C* unit, int32_t spellId, bool casting, bool precastStart, uint32_t* anim) {
    if (!unit || !HasVisual(spellId)) {
        return false;
    }

    WOWGUID guid = unit->m_obj->m_guid;
    Context* context = FindContext(casting ? KIND_CAST : KIND_CHANNEL, guid, spellId, 0, casting);
    int32_t startEvent = casting ? EVENT_PRECAST_START : EVENT_CHANNEL_START;

    if (!context) {
        return false;
    }

    for (const Play& play : context->m_plays) {
        if (play.m_event->m_startEvent != startEvent || !play.m_started || play.m_stopped || play.m_persistent || !play.m_kit->m_hasAnim || play.m_owner != guid) {
            continue;
        }

        const SpellVisualKitRec& kit = s_data->m_subKits[play.m_kit->m_subs[0]].m_kit;
        int32_t id = (precastStart && kit.m_startAnimID > 0) ? kit.m_startAnimID : kit.m_animID;

        if (id > 0) {
            *anim = static_cast<uint32_t>(id);
            return true;
        }
    }

    return false;
}

int32_t GetMountAnim(CGUnit_C* unit, int32_t spellId) {
    if (!unit || !HasVisual(spellId)) {
        return -1;
    }

    const VisualEntry* visual = SelectVisual(spellId, unit->m_obj->m_guid);

    if (!visual) {
        return -1;
    }

    for (const RetailSpellVisualEventRec& row : visual->m_events) {
        const KitEntry* kit = row.m_startEvent == EVENT_AURA_START ? FindKit(row.m_spellVisualKitID) : nullptr;

        if (!kit || !kit->m_hasAnim) {
            continue;
        }

        int32_t anim = s_data->m_subKits[kit->m_subs[0]].m_kit.m_animID;

        if (anim >= 0) {
            return anim;
        }
    }

    return -1;
}

static int32_t OccupancyStart(bool hasPlayers) {
    return hasPlayers ? EVENT_AREATRIGGER_OCCUPIED_START : EVENT_AREATRIGGER_EMPTY_START;
}

static int32_t OccupancyEnd(bool hasPlayers) {
    return hasPlayers ? EVENT_AREATRIGGER_OCCUPIED_END : EVENT_AREATRIGGER_EMPTY_END;
}

static void EndPlays(Context& context, int32_t event, uint32_t now) {
    context.m_eventTime[event] = now;
    context.m_eventSeen[event] = true;

    for (Play& play : context.m_plays) {
        if (!play.m_persistent && !play.m_hasEnd && play.m_event->m_endEvent == event) {
            play.m_hasEnd = true;
            play.m_endAt = now + static_cast<uint32_t>(std::max(RandomRange(play.m_event->m_endMinOffsetMs, play.m_event->m_endMaxOffsetMs), 0));
        }
    }
}

static void StartRows(Context& context, int32_t event, uint32_t now, bool oneShots) {
    context.m_eventTime[event] = now;
    context.m_eventSeen[event] = true;

    for (const RetailSpellVisualEventRec& row : context.m_visual->m_events) {
        if (row.m_startEvent != event) {
            continue;
        }

        if (oneShots ? row.m_endEvent != EVENT_NEVER : (event == EVENT_AREATRIGGER_START && row.m_endEvent != EVENT_AREATRIGGER_END && row.m_endEvent != EVENT_NEVER)) {
            continue;
        }

        Schedule(context, row, WOWGUID(), nullptr, now);
    }
}

static Context* FindAreaTrigger(CGDynamicObject_C* object) {
    return FindContext(KIND_AREATRIGGER, object->m_obj->m_guid, 0, 0, true);
}

void OnAreaTriggerStart(CGDynamicObject_C* object, int32_t spellId, bool hasPlayers) {
    if (!HasVisual(spellId) || FindAreaTrigger(object)) {
        return;
    }

    WOWGUID caster = object->m_dynamicObject->m_caster;
    const VisualEntry* visual = SelectVisual(spellId, caster);

    if (!visual) {
        return;
    }

    Context& context = CreateContext(KIND_AREATRIGGER, spellId, visual, caster);
    context.m_target = object->m_obj->m_guid;
    context.m_hasDest = true;
    context.m_dest = object->GetRawPosition();
    context.m_destTransport.m_guid = object->GetTransportGUID();

    uint32_t now = Now();
    StartRows(context, EVENT_AREATRIGGER_START, now, false);
    StartRows(context, OccupancyStart(hasPlayers), now, false);
}

void OnAreaTriggerPlayersChanged(CGDynamicObject_C* object, bool hasPlayers) {
    Context* context = FindAreaTrigger(object);

    if (!context) {
        return;
    }

    uint32_t now = Now();
    EndPlays(*context, OccupancyEnd(!hasPlayers), now);
    context->m_eventSeen[OccupancyEnd(hasPlayers)] = false;
    StartRows(*context, OccupancyStart(hasPlayers), now, false);
}

void OnAreaTriggerEnd(CGDynamicObject_C* object, bool destroyed) {
    Context* context = FindAreaTrigger(object);

    if (!context) {
        return;
    }

    uint32_t now = Now();
    bool occupied = context->m_eventSeen[EVENT_AREATRIGGER_OCCUPIED_START] && !context->m_eventSeen[EVENT_AREATRIGGER_OCCUPIED_END];
    context->m_dest = object->GetRawPosition();
    context->m_destTransport.m_guid = object->GetTransportGUID();

    for (Play& play : context->m_plays) {
        if (!play.m_started) {
            play.m_started = true;
            play.m_stopped = true;
            continue;
        }

        if (play.m_stopped) {
            continue;
        }

        StopPlay(play);

        for (CEffect* effect = object->m_effectList; effect; effect = effect->m_next) {
            if (effect->m_visualInstance == play.m_instance && !effect->m_expireTime) {
                effect->m_expireTime = now + AREATRIGGER_LINGER_MS;
            }
        }
    }

    EndPlays(*context, EVENT_AREATRIGGER_END, now);
    EndPlays(*context, OccupancyEnd(occupied), now);
    MarkGone(*context);

    if (destroyed) {
        StartRows(*context, EVENT_AREATRIGGER_END, now, true);
        StartRows(*context, OccupancyEnd(occupied), now, true);
    }
}

static void Rebuild(const char* stem) {
    Build();
}

class RetailVisualsModule : public Module {
    public:
    const char* Name() const override {
        return "RetailVisuals";
    }

    void OnInitializeGlobal() override {
        static const char* const s_tables[] = {
            "RetailSpellXSpellVisual",
            "RetailSpellVisual",
            "RetailSpellVisualEvent",
            "RetailSpellVisualKit",
            "RetailSpellVisualKitEffect",
            "RetailSpellVisualKitModelAttach",
            "RetailSpellVisualAnim",
            "RetailSpellVisualMissile",
            "SpellVisualEffectName",
        };

        for (const char* table : s_tables) {
            DB::OnTableReloaded(table, Rebuild);
        }
    }

    void OnClientDBInitialized() override {
        Build();
    }

    void OnDestroyGame() override {
        s_contexts.clear();
    }

    void OnIdle() override {
        Update();
        SyncEffects();
        FinishEffects();
    }
};

Module* GetModule() {
    static RetailVisualsModule s_module;
    return &s_module;
}

}
