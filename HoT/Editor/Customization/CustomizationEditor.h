#ifndef HOT_EDITOR_CUSTOMIZATION_CUSTOMIZATIONEDITOR_H
#define HOT_EDITOR_CUSTOMIZATION_CUSTOMIZATIONEDITOR_H

#include <cstdint>

class CGUnit_C;
class ComponentData;

// Client half of the customization editor: CharSections queries for Lua and client only look overrides on units in the world.
namespace HoT::Editor::Customization {

void Apply();
void OnIdle();
void OnGameDestroy();

// A CharSections, CharHairGeosets or CreatureDisplayInfoExtra row was written, lookups and the units that show it are rebuilt on the next idle.
void OnRowWritten(const char* stem, int32_t id, bool inserted);

// Rebuilds the CharSections lookup now when a written row moved, so previews and queries in the same frame see it.
void FlushLookups();

// Called while a unit builds its character component, true when the editor overrides its look.
bool ApplyOverride(const CGUnit_C* unit, ComponentData* data);

}

#endif
