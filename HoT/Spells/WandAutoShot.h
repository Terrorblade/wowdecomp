#ifndef HOT_SPELLS_WANDAUTOSHOT_H
#define HOT_SPELLS_WANDAUTOSHOT_H

#include <cstdint>

class CGPlayer_C;

// Toggle Auto Shot with a wand: auto combat fires Shoot instead of Auto Shot, which a wand cannot use.
namespace HoT::WandAutoShot {

// Picks Shoot or Auto Shot for the ranged weapon, false while the shot has to wait for another spell.
// Runs in CGPlayer_C::AutoCombatModeEventHandler while nothing repeats.
bool SelectSpell(CGPlayer_C* player);

// Forgetting Auto Shot turns auto ranged combat off, also while a wand has Shoot in its place.
void OnSpellForgotten(int32_t spellId);

}

#endif
