#ifndef HOT_ANIMATION_UNITANIMKITS_H
#define HOT_ANIMATION_UNITANIMKITS_H

#include <cstdint>
#include "HoT/Animation/AnimKit.h"

class CGUnit_C;
class CM2Model;

// Retail CUnitDisplay keeps an AnimKit manager per unit and spell visual AnimKits play on it.
// The 3.3.5 unit animation code still drives the model, so a bone a kit holds is skipped in
// CGUnit_C::SetKeyBoneSequence and the unit's base animation is refreshed when the kit lets go.
namespace HoT::AnimKit {

// Plays a kit on the unit. A held kit runs until UnitStopAnimKit, otherwise it ends on its own.
AnimKitHandle UnitPlayAnimKit(CGUnit_C* unit, int32_t animKitID, int32_t instanceID, bool hold);

// Stops a held kit, its OneShotStopAnimKit plays when it has one.
void UnitStopAnimKit(uint64_t guid, AnimKitHandle& handle);

// The unit's manager, made on first use when create is set.
CAnimKitManager* UnitAnimKitManager(CGUnit_C* unit, bool create);

// True when a kit holds the bone set of boneId, or a set above it, on the unit's own model, so the
// stock call is skipped. The full body set gives way while the legs move.
bool UnitAnimKitClaimsBone(CGUnit_C* unit, CM2Model* model, uint32_t boneId);

// Called from CGUnit_C::AnimEndCallback, the unit keeps its sequence callback and the manager hears ends through it.
void UnitAnimKitSequenceEnded(CGUnit_C* unit, CM2Model* model, uint32_t boneId, uint32_t sequenceId, int32_t interrupted);

// Per frame: follows model swaps, frees managers of units that are gone, refreshes base animations.
void UnitAnimKitsUpdate();
void UnitAnimKitsShutdown();

}

#endif
