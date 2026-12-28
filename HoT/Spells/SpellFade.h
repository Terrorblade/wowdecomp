#ifndef HOT_SPELLS_SPELLFADE_H
#define HOT_SPELLS_SPELLFADE_H

#include "WoW/Source/Object/WGUID.h"

class BlizzardObject;
class CEffect;
class CGObject_C;
class CGUnit_C;
class CLightning;
class CMissile;

namespace HoT {
class Module;
}

// Fades the spell effects and summons of other friendly players.
namespace HoT::SpellFade {

// Effects created while a scope is open belong to its caster.
class CasterScope {
    public:
    explicit CasterScope(WOWGUID caster);
    ~CasterScope();

    CasterScope(const CasterScope&) = delete;
    CasterScope& operator=(const CasterScope&) = delete;

    private:
    WOWGUID m_previous;
};

WOWGUID CurrentCaster();

// The kit's own caster, then the open scope, then the object playing the kit.
WOWGUID KitCaster(WOWGUID caster, const CGObject_C* object);

float ObjectFactor(const CGObject_C* object);

// Last factor the object was drawn with, for an object that is being removed.
float RemovedObjectFactor(const CGObject_C* object);

void ApplyToEffect(CEffect* effect);
void ApplyToMissile(CMissile* missile);
void ApplyToMissiles(CMissile* list);

// Undoes the fade so the missile code can recompute its own.
void ResetMissiles(CMissile* list);

void ApplyToLightning(CLightning* lightning, uint64_t caster);
void ApplyToBlizzard(BlizzardObject* object);

Module* GetModule();

}

#endif
