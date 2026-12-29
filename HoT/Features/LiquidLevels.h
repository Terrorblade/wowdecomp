#ifndef HOT_FEATURES_LIQUIDLEVELS_H
#define HOT_FEATURES_LIQUIDLEVELS_H

#include <cstdint>

namespace HoT {
class Module;
}

class CMapChunk;

// Terrain water or lava the server raises and lowers over time: a lake draining, lava welling up.
namespace HoT::LiquidLevels {

// Moves every surface authored at `level` on that map from one offset to another, in yards. The last offset stays until
// another is sent or the map is left.
void Move(int32_t mapId, float level, float from, float to, uint32_t durationMs);

// Once a frame, before the world is drawn.
void Update();

// How far the surface authored at that height is moved now.
float Offset(float authoredHeight);

// A chunk has made its surfaces, at their authored height.
void OnLiquidsCreated(CMapChunk* chunk);

// The map is being unloaded.
void OnWorldUnload();

Module* GetModule();

}

#endif
