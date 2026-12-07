#ifndef HOT_EDITOR_COLLISION_VMAPSTORE_H
#define HOT_EDITOR_COLLISION_VMAPSTORE_H

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>
#include "Engine/Source/Tempest/C3Vector.h"
#include "Engine/Source/Tempest/CImVector.h"

// The server vmaps of one map (vmtree, vmtiles and the vmo models they spawn) read from the local vmaps folder.
namespace HoT::Editor::Collision::VMap {

enum COLOR_MODE {
    COLOR_KIND = 0,
    COLOR_SLOPE = 1,
};

struct DrawOptions {
    bool m_fill;
    bool m_wire;
    float m_radius;
};

struct SpawnInfo {
    int32_t m_tileX = 0;
    int32_t m_tileY = 0;
    uint32_t m_index = 0;
    uint32_t m_id = 0;
    uint32_t m_flags = 0;
    uint32_t m_adtId = 0;
    uint32_t m_treeIndex = 0;
    uint32_t m_triangles = 0;
    bool m_m2 = false;
    bool m_modelMissing = false;
    std::string m_name;
    C3Vector m_position;
    C3Vector m_rotation;
    float m_scale = 1.0f;
    C3Vector m_hit;
};

struct TileGeometry {
    std::vector<float> m_solidVerts;
    std::vector<int32_t> m_solidTris;
    std::vector<float> m_liquidVerts;
    std::vector<int32_t> m_liquidTris;
    std::vector<uint8_t> m_liquidAreas;
    uint32_t m_spawns = 0;
    std::vector<std::string> m_missingModels;
};

bool CollectTileGeometry(const std::string& root, uint32_t mapId, int32_t gx, int32_t gy, const std::unordered_map<uint32_t, uint8_t>& liquidAreas,
    TileGeometry& out, std::string& error);

bool Open(uint32_t mapId);
void Close();
bool IsOpen();
const std::string& Error();
uint32_t LoadedTiles();
uint32_t SpawnCount();
uint32_t ModelCount();
uint32_t MissingModels();

void Stream(const C3Vector& center, int32_t range);
void Reload();

// Wire and color mode are baked into the tile meshes, changing them rebuilds the loaded tiles.
void SetBuildOptions(bool wire, int32_t colorMode);

void Draw(const C3Vector& center, const DrawOptions& options);
bool Pick(const C3Vector& start, const C3Vector& dir, float& distance, SpawnInfo& info);
void DrawSpawn(int32_t tileX, int32_t tileY, uint32_t index, CImVector color);

// Appends the tree, the tiles around center and the missing models to a debug report.
void AppendDebug(std::string& out, const C3Vector& center, float radius);

// Spawn position in world coordinates, the files hold the server's internal mirrored ones.
C3Vector SpawnWorldPosition(const C3Vector& internal);

}

#endif
