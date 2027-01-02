#ifndef HOT_SPELLS_RETAILVISUALS_H
#define HOT_SPELLS_RETAILVISUALS_H

#include <cstdint>
#include "WoW/Source/Object/WGUID.h"

class C44Matrix;
class CEffect;
class CGDynamicObject_C;
class CGUnit_C;
class CM2Model;
class CMissile;
class PendingSpellCastData;
class SpellRec;
class SpellVisualKitModelAttachRec;
class SpellVisualRec;
struct SpellCastTargetPoint;

template <class T>
class TSStackArray;

namespace HoT {
class Module;
}

// Plays spell visuals in the retail event model from the Retail*.dbc tables, see RetailSpellVisuals.md.
namespace HoT::RetailVisuals {

// Kit, attach and missile visual records made from retail rows carry this bit in their id.
const int32_t SYNTHETIC_ID = 0x40000000;

bool HasVisual(int32_t spellId);

// A spell with a retail visual shows no stock visual.
void HideStockVisual(SpellRec* rec);

bool IsRetailKit(uint32_t kitId);
uint32_t GetAttachCount(uint32_t kitId);
const SpellVisualKitModelAttachRec* GetAttach(uint32_t kitId, uint32_t index);

bool IsRetailAttach(const SpellVisualKitModelAttachRec* attach);

// Retail SpellVisualKitModelAttach flag 0x8: on an area trigger the model is sized to the
// trigger shape and the effect name scale window does not clamp it.
bool ScalesToAreaTrigger(const SpellVisualKitModelAttachRec* attach);
void ApplyAttach(const SpellVisualKitModelAttachRec* attach, uint32_t seed, uint32_t spellId, C44Matrix& matrix, float facing);

// Effects created while a scope is open belong to that kit instance.
class InstanceScope {
    public:
    explicit InstanceScope(uint32_t instance);
    ~InstanceScope();

    InstanceScope(const InstanceScope&) = delete;
    InstanceScope& operator=(const InstanceScope&) = delete;

    private:
    uint32_t m_previous;
};

uint32_t CurrentInstance();
uint32_t NewSeed();

// Returns true when the effect belongs to a retail attach and its sequences were set up.
bool OnEffectModelLoaded(CEffect* effect, CM2Model* model);

// Frees the AnimKit state of an effect, called from the CEffect destructor.
void OnEffectDestroyed(CEffect* effect);

// Retail attach flag 0x2: a model synced to its owner's pose does not play the $HIT wound animation.
bool SkipsWoundAnim(const SpellVisualKitModelAttachRec* attach);

// Missiles made while a scope is open belong to that cast.
class CastScope {
    public:
    explicit CastScope(uint32_t cast, const SpellVisualRec* visual);
    ~CastScope();

    CastScope(const CastScope&) = delete;
    CastScope& operator=(const CastScope&) = delete;

    private:
    uint32_t m_previousCast;
    const SpellVisualRec* m_previousVisual;
};

void TagMissile(CMissile* missile);

// The retail missile visual when one is given, else the spell's own.
const SpellVisualRec* MissileMotionVisual(const SpellVisualRec* visual, const SpellVisualRec* spellVisual);

void OnPrecastStart(CGUnit_C* unit, const PendingSpellCastData* data, const SpellRec* spell);
void OnPrecastEnd(CGUnit_C* unit, int32_t spellId);

// Returns the cast id, 0 when the spell has no retail visual.
uint32_t OnSpellGo(CGUnit_C* unit, const SpellRec* spell, const PendingSpellCastData* data, const TSStackArray<WOWGUID>& hits, const TSStackArray<SpellCastTargetPoint>& points);
uint32_t GetMissileCount(uint32_t cast);
const SpellVisualRec* GetMissile(uint32_t cast, uint32_t index);
void OnMissilesCreated(uint32_t cast, CGUnit_C* unit);

void OnMissileFired(CMissile* missile);
void OnMissileArrived(CMissile* missile, CGUnit_C* target);

void OnAuraApplied(CGUnit_C* unit, uint32_t index, const SpellRec* spell, WOWGUID creator);
void OnAuraRemoved(CGUnit_C* unit, uint32_t index, int32_t spellId);

void OnChannelStart(CGUnit_C* unit, const SpellRec* spell);
void OnChannelEnd(CGUnit_C* unit, int32_t spellId);

// The precast or channel animation a retail kit holds on the unit.
bool GetKitAnim(CGUnit_C* unit, int32_t spellId, bool casting, bool precastStart, uint32_t* anim);

// The rider pose the aura applied kit of a retail mount visual plays, -1 when it has none.
int32_t GetMountAnim(CGUnit_C* unit, int32_t spellId);

void OnAreaTriggerStart(CGDynamicObject_C* object, int32_t spellId, bool hasPlayers);
void OnAreaTriggerPlayersChanged(CGDynamicObject_C* object, bool hasPlayers);
void OnAreaTriggerEnd(CGDynamicObject_C* object, bool destroyed);

Module* GetModule();

}

#endif
