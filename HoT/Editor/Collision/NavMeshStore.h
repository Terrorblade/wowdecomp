#ifndef HOT_EDITOR_COLLISION_NAVMESHSTORE_H
#define HOT_EDITOR_COLLISION_NAVMESHSTORE_H

#include <cstdint>
#include <string>
#include "DetourNavMesh.h"
#include "Engine/Source/Tempest/C3Vector.h"
#include "Engine/Source/Tempest/CImVector.h"

class dtNavMeshQuery;

// The server navmesh of one map, loaded tile by tile from the local mmaps folder like the server's MMapManager.
namespace HoT::Editor::Collision::NavMesh {

// Must match the server's MMAP_VERSION and NavArea values.
static const uint32_t kMmapMagic = 0x4D4D4150;
static const uint32_t kMmapVersion = 16;

enum NAV_AREA {
    NAV_AREA_EMPTY = 0,
    NAV_AREA_GROUND = 11,
    NAV_AREA_GROUND_STEEP = 10,
    NAV_AREA_WATER = 9,
    NAV_AREA_MAGMA_SLIME = 8,
    NAV_AREA_SHALLOW_LIQUID = 7,
};

enum NAV_FLAG {
    NAV_GROUND = 0x01,
    NAV_GROUND_STEEP = 0x02,
    NAV_WATER = 0x04,
    NAV_MAGMA_SLIME = 0x08,
    NAV_SHALLOW_LIQUID = 0x10,
};

struct DrawOptions {
    bool m_polys;
    bool m_edges;
    float m_radius;
};

struct PolyInfo {
    dtPolyRef m_ref = 0;
    uint8_t m_area = 0;
    uint16_t m_flags = 0;
    int32_t m_tileX = 0;
    int32_t m_tileY = 0;
    uint32_t m_index = 0;
    uint32_t m_vertCount = 0;
    bool m_offMesh = false;
    C3Vector m_hit;
};

bool Open(uint32_t mapId);
void Close();
bool IsOpen();
uint32_t MapId();
const std::string& Error();
uint32_t LoadedTiles();
uint32_t MissingTiles();

// Loads at most one tile per call, nearest first, within range tiles of center.
void Stream(const C3Vector& center, int32_t range);
// Drops every tile so they load again from disk, the map params included.
void Reload();
void DropTile(int32_t gx, int32_t gy);

dtNavMesh* Mesh();
dtNavMeshQuery* Query();

void Draw(const C3Vector& center, const DrawOptions& options);
void DrawPoly(dtPolyRef ref, CImVector color);
bool Pick(const C3Vector& start, const C3Vector& dir, float& distance, PolyInfo& info);
bool Describe(dtPolyRef ref, PolyInfo& info);

// Appends the map params, the tiles around center and nearest polygon probes to a debug report.
void AppendDebug(std::string& out, const C3Vector& center, const C3Vector* player, float radius);

const char* AreaName(uint8_t area);
CImVector AreaColor(uint8_t area, uint8_t alpha);

C3Vector ToWorld(const float* v);
void ToNav(const C3Vector& p, float* out);

}

#endif
