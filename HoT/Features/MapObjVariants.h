#ifndef HOT_FEATURES_MAPOBJVARIANTS_H
#define HOT_FEATURES_MAPOBJVARIANTS_H

#include <cstdint>

namespace HoT {
class Module;
}

// Server chosen WMO files for ADT placements, by MODF uniqueId.
namespace HoT::MapObjVariants {

// File to load for a new ADT placement; remembers the placement's own file.
const char* Resolve(uint32_t uniqueId, const char* fileName);

// The map is being unloaded.
void OnWorldUnload();

Module* GetModule();

}

#endif
