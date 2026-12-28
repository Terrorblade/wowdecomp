#include <algorithm>
#include <unordered_map>
#include "HoT/Spells/SpellFade.h"
#include "HoT/Core/CVars.h"
#include "HoT/Core/Modules.h"
#include "Engine/Source/Model2/M2Model.h"
#include "Engine/Source/Services/Lightning.h"
#include "WoW/Source/DB/Rec/SpellChainEffectsRec.h"
#include "WoW/Source/Magic/MagicClient/SpellVisuals.h"
#include "WoW/Source/Object/ObjectClient/DynamicObject_C.h"
#include "WoW/Source/Object/ObjectClient/Effect_C.h"
#include "WoW/Source/Object/ObjectClient/GameObject_C.h"
#include "WoW/Source/Object/ObjectClient/Missile_C.h"
#include "WoW/Source/Object/ObjectClient/Player_C.h"
#include "WoW/Source/Object/ObjectClient/Unit_C.h"
#include "WoW/Source/Object/ObjectClient/Vehicle_C.h"
#include "WoW/Source/ObjectMgrClient/ObjectMgrClient.h"
#include "WoW/Source/Ui/GameUI.h"
#include "WoW/Source/WorldClient/FrameTime.h"

namespace HoT::SpellFade {

static const uint32_t REFRESH_MS = 250;
static const size_t MAX_CACHED = 1024;
static const uint32_t MAX_OWNER_DEPTH = 4;

struct Cached {
    bool m_faded = false;
    uint32_t m_checkedMs = 0;
};

using Cache = std::unordered_map<uint64_t, Cached>;

static float s_effectOpacity = 1.0f;
static float s_summonOpacity = 1.0f;
// Stays set once a fade was used, so raising the setting restores what was faded.
static bool s_used = false;
static WOWGUID s_scopeCaster{ 0 };
static Cache s_casters;
static Cache s_summons;

static float Opacity(const char* value) {
    float opacity = std::clamp(CVars::Int(value), 0, 100) / 100.0f;

    if (opacity < 1.0f) {
        s_used = true;
    }

    return opacity;
}

static void OnEffectOpacityChanged(const char* value) {
    s_effectOpacity = Opacity(value);
}

static void OnSummonOpacityChanged(const char* value) {
    s_summonOpacity = Opacity(value);
}

static void Reset() {
    s_casters.clear();
    s_summons.clear();
}

template<class Check>
static bool Lookup(Cache& cache, uint64_t guid, Check check) {
    uint32_t now = FrameTime::s_curTimeMs;
    auto it = cache.find(guid);

    if (it != cache.end() && now - it->second.m_checkedMs < REFRESH_MS) {
        return it->second.m_faded;
    }

    if (it == cache.end() && cache.size() >= MAX_CACHED) {
        cache.clear();
    }

    bool faded = check();
    cache[guid] = { faded, now };

    return faded;
}

static CGUnit_C* FindUnit(WOWGUID guid) {
    return static_cast<CGUnit_C*>(ClntObjMgrObjectPtr(guid, TYPE_UNIT, __FILE__, __LINE__));
}

// Hostile players and their summons are never faded.
static bool IsOtherFriendlyPlayers(WOWGUID guid) {
    CGPlayer_C* self = ClntObjMgrGetActivePlayerObj();
    WOWGUID selfGuid = ClntObjMgrGetActivePlayer();

    if (!self) {
        return false;
    }

    CGGameObject_C* gameObject = static_cast<CGGameObject_C*>(ClntObjMgrObjectPtr(guid, TYPE_GAMEOBJECT, __FILE__, __LINE__));

    if (gameObject) {
        guid = gameObject->m_gameObject->m_createdBy;
    }

    CGUnit_C* unit = guid ? FindUnit(guid) : nullptr;
    CGUnit_C* owner = unit;

    for (uint32_t i = 0; owner && i < MAX_OWNER_DEPTH; i++) {
        if (owner == self || owner->m_unit->m_unitFieldCharmedby == selfGuid) {
            return false;
        }

        if (owner->m_obj->m_type & TYPE_PLAYER) {
            return !self->CanAttack(unit) && !self->CanAttack(owner);
        }

        WOWGUID next = owner->m_unit->m_unitFieldSummonedby;

        if (!next) {
            next = owner->m_unit->m_unitFieldCreatedby;
        }

        owner = next ? FindUnit(next) : nullptr;
    }

    return false;
}

static bool IsFadedCaster(WOWGUID guid) {
    if (!guid || guid == ClntObjMgrGetActivePlayer()) {
        return false;
    }

    return Lookup(s_casters, guid.m_guid, [guid] { return IsOtherFriendlyPlayers(guid); });
}

static float EffectFactor(WOWGUID caster) {
    return s_effectOpacity < 1.0f && IsFadedCaster(caster) ? s_effectOpacity : 1.0f;
}

// Vehicles and anything that can be talked to stay visible.
static bool IsFadedSummon(const CGUnit_C* unit) {
    WOWGUID guid = unit->m_obj->m_guid;

    return Lookup(s_summons, guid.m_guid, [unit, guid] {
        if (unit->m_unit->m_unitNpcFlags || (unit->m_vehicle && unit->m_vehicle->m_vehicleRec)) {
            return false;
        }

        return IsFadedCaster(guid);
    });
}

CasterScope::CasterScope(WOWGUID caster) : m_previous(s_scopeCaster) {
    s_scopeCaster = caster;
}

CasterScope::~CasterScope() {
    s_scopeCaster = this->m_previous;
}

WOWGUID CurrentCaster() {
    return s_scopeCaster;
}

WOWGUID KitCaster(WOWGUID caster, const CGObject_C* object) {
    if (caster) {
        return caster;
    }

    return s_scopeCaster ? s_scopeCaster : object->m_obj->m_guid;
}

float ObjectFactor(const CGObject_C* object) {
    if (!s_used) {
        return 1.0f;
    }

    uint32_t type = object->m_obj->m_type;

    if (type & TYPE_PLAYER) {
        return 1.0f;
    }

    if (type & TYPE_UNIT) {
        if (s_summonOpacity >= 1.0f || object->m_obj->m_guid == CGGameUI::m_lockedTarget) {
            return 1.0f;
        }

        return IsFadedSummon(static_cast<const CGUnit_C*>(object)) ? s_summonOpacity : 1.0f;
    }

    if (type & TYPE_DYNAMICOBJECT) {
        return EffectFactor(static_cast<const CGDynamicObject_C*>(object)->m_dynamicObject->m_caster);
    }

    if (type & TYPE_GAMEOBJECT) {
        const CGGameObjectData* data = static_cast<const CGGameObject_C*>(object)->m_gameObject;
        return data->m_typeID == TYPE_TRAP ? EffectFactor(data->m_createdBy) : 1.0f;
    }

    return 1.0f;
}

float RemovedObjectFactor(const CGObject_C* object) {
    if (!s_used) {
        return 1.0f;
    }

    if (!(object->m_obj->m_type & TYPE_UNIT)) {
        return ObjectFactor(object);
    }

    WOWGUID guid = object->m_obj->m_guid;
    auto it = s_summons.find(guid.m_guid);

    if (it == s_summons.end() || !it->second.m_faded || guid == CGGameUI::m_lockedTarget) {
        return 1.0f;
    }

    return s_summonOpacity;
}

void ApplyToEffect(CEffect* effect) {
    if (!s_used || !effect->m_casterGuid || !effect->m_model || effect->m_mountTransition) {
        return;
    }

    float factor = EffectFactor(effect->m_casterGuid);

    // The model already inherits the fade of the object it is attached to.
    if (factor < 1.0f && effect->m_model->m_attachParent && !(effect->m_flags & CEffect::EFFECT_IGNORE_PARENT_EFFECTIVE_ALPHA)) {
        CGObject_C* object = ClntObjMgrObjectPtr(effect->m_targetGuid, TYPE_OBJECT, __FILE__, __LINE__);
        float inherited = object ? ObjectFactor(object) : 1.0f;
        factor = factor < inherited ? factor / inherited : 1.0f;
    }

    effect->m_model->m_fadeAlpha = factor;
}

void ApplyToMissile(CMissile* missile) {
    if (!s_used || !missile->m_model) {
        return;
    }

    float factor = EffectFactor(missile->m_casterGuid);

    if (missile->m_model->m_fadeAlpha > factor) {
        missile->m_model->m_fadeAlpha = factor;
    }
}

void ApplyToMissiles(CMissile* list) {
    if (!s_used) {
        return;
    }

    for (CMissile* missile = list; missile; missile = missile->m_next) {
        ApplyToMissile(missile);
    }
}

void ResetMissiles(CMissile* list) {
    if (!s_used) {
        return;
    }

    for (CMissile* missile = list; missile; missile = missile->m_next) {
        if (missile->m_model) {
            missile->m_model->m_fadeAlpha = 1.0f;
        }
    }
}

void ApplyToLightning(CLightning* lightning, uint64_t caster) {
    if (!s_used || !lightning || !lightning->m_chainEffects) {
        return;
    }

    const SpellChainEffectsRec* chainEffects = lightning->m_chainEffects;
    uint8_t alpha = static_cast<uint8_t>(static_cast<uint8_t>(chainEffects->m_alpha) * EffectFactor(WOWGUID{ caster }));

    if (lightning->m_color.a == alpha) {
        return;
    }

    lightning->m_color.a = alpha;

    // Pulsing beams rebuild their vertex alpha from the colour every frame.
    if (chainEffects->m_flags & SpellChainEffectsRec::PULSE) {
        return;
    }

    for (uint32_t i = 0; i < lightning->m_colors.Count(); i++) {
        lightning->m_colors.m_data[i].a = alpha;
    }
}

void ApplyToBlizzard(BlizzardObject* object) {
    if (!s_used) {
        return;
    }

    float factor = EffectFactor(object->m_casterGuid);

    for (Shard* shard = object->m_shards.Head(); shard; shard = object->m_shards.Next(shard)) {
        if (shard->m_model) {
            shard->m_model->m_fadeAlpha = factor;
        }
    }
}

class SpellFadeModule : public Module {
    public:
    const char* Name() const override {
        return "SpellFade";
    }

    void OnInitializeGlobal() override {
        CVars::Register("otherSpellEffectOpacity", "Opacity of other friendly players' spell effects, as a percent. 100 shows them normally.", "100", OnEffectOpacityChanged);
        CVars::Register("otherSummonOpacity", "Opacity of other friendly players' pets and summons, as a percent. 100 shows them normally.", "100", OnSummonOpacityChanged);
    }

    void OnEnterWorld() override {
        Reset();
    }
};

Module* GetModule() {
    static SpellFadeModule module;
    return &module;
}

}
