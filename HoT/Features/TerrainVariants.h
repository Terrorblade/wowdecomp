#ifndef HOT_FEATURES_TERRAINVARIANTS_H
#define HOT_FEATURES_TERRAINVARIANTS_H

#include <cstddef>
#include <cstdint>

namespace HoT {
class Module;
}

// A server chosen copy of the current map's ADTs, with the minimap, world map, area and time of day that go with it.
namespace HoT::TerrainVariants {

// File of one of the current map's tiles: the variant's if it has that tile, else the map's own.
void TilePath(int32_t x, int32_t y, char* path, size_t size);

// True once after the shown terrain changed: every tile is to be purged and loaded again.
bool TakeReload();

// Directory to look minimap tiles up in first, or null.
const char* MinimapDirectory(int32_t mapId);

// World map picture for that map, or null.
const char* WorldMapName(int32_t mapId);

// The area every terrain chunk and building reports while a variant is shown, 0 for their own.
int32_t AreaId();

// Minutes since midnight the map is held at, -1 for its own.
int32_t TimeOfDay(int32_t mapId);

// The map is being unloaded.
void OnWorldUnload();

Module* GetModule();

}

#endif
