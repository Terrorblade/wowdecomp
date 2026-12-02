#ifndef HOT_EDITOR_COLLISION_PATHTEST_H
#define HOT_EDITOR_COLLISION_PATHTEST_H

#include <cstdint>
#include <vector>
#include "DetourNavMesh.h"
#include "Engine/Source/Tempest/C3Vector.h"

class dtNavMeshQuery;

// The server PathGenerator's navmesh query (BuildPolyPath, BuildPointPath, FindSmoothPath) without the unit and vmap parts.
namespace HoT::Editor::Collision::PathTest {

// Same values and meaning as the server's PathType.
enum PATH_TYPE {
    PATHFIND_BLANK = 0x00,
    PATHFIND_NORMAL = 0x01,
    PATHFIND_SHORTCUT = 0x02,
    PATHFIND_INCOMPLETE = 0x04,
    PATHFIND_NOPATH = 0x08,
    PATHFIND_NOT_USING_PATH = 0x10,
    PATHFIND_SHORT = 0x20,
    PATHFIND_FARFROMPOLY_START = 0x40,
    PATHFIND_FARFROMPOLY_END = 0x80,
};

static const uint32_t kMaxPathLength = 74;
static const uint32_t kMaxPointPathLength = 74;

struct Settings {
    uint16_t m_includeFlags;
    uint16_t m_excludeFlags;
    bool m_straight;
    bool m_raycast;
    uint32_t m_pointLimit;
};

struct Result {
    uint32_t m_type = PATHFIND_BLANK;
    std::vector<C3Vector> m_points;
    std::vector<dtPolyRef> m_polys;
    C3Vector m_actualEnd;
    float m_startDistance = 0.0f;
    float m_endDistance = 0.0f;
    float m_length = 0.0f;
    bool m_budgetExhausted = false;
    bool m_noTile = false;
};

void Compute(const dtNavMesh* mesh, const dtNavMeshQuery* query, const C3Vector& start, const C3Vector& end, const Settings& settings, Result& result);

// Readable list of the type bits, "NORMAL | SHORT".
void TypeText(uint32_t type, char* buffer, uint32_t size);

}

#endif
