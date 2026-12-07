#include "HoT/Editor/Collision/NavMeshStore.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <vector>
#include "DetourAlloc.h"
#include "DetourCommon.h"
#include "DetourNavMeshQuery.h"
#include "HoT/Editor/Collision/CollisionFiles.h"
#include "HoT/Editor/Collision/Overlay.h"

namespace HoT::Editor::Collision::NavMesh {

// Same node budget as the server's MMapManager.
static const int32_t kQueryNodes = 2048;
static const float kFillLift = 0.06f;
static const float kEdgeLift = 0.12f;

struct MmapTileHeader {
    uint32_t m_magic;
    uint32_t m_dtVersion;
    uint32_t m_mmapVersion;
    uint32_t m_size;
    char m_usesLiquids;
    char m_padding[3];
};

static_assert(sizeof(MmapTileHeader) == 20, "MmapTileHeader is 20 bytes on disk");

struct Tile {
    dtTileRef m_ref = 0;
    bool m_missing = false;
    Overlay::CellMesh m_mesh;
};

static uint32_t s_mapId = 0;
static bool s_open = false;
static std::string s_error;
static dtNavMesh* s_mesh = nullptr;
static dtNavMeshQuery* s_query = nullptr;
static std::map<uint32_t, Tile> s_tiles;

static uint32_t TileKey(int32_t gx, int32_t gy) {
    return (static_cast<uint32_t>(gx) << 16) | static_cast<uint32_t>(gy);
}

C3Vector ToWorld(const float* v) {
    return C3Vector(v[2], v[0], v[1]);
}

void ToNav(const C3Vector& p, float* out) {
    out[0] = p.y;
    out[1] = p.z;
    out[2] = p.x;
}

const char* AreaName(uint8_t area) {
    switch (area) {
        case NAV_AREA_GROUND:
            return "Ground";
        case NAV_AREA_GROUND_STEEP:
            return "Steep ground";
        case NAV_AREA_WATER:
            return "Water";
        case NAV_AREA_MAGMA_SLIME:
            return "Magma / slime";
        case NAV_AREA_SHALLOW_LIQUID:
            return "Shallow liquid";
        case NAV_AREA_EMPTY:
            return "Empty";
        default:
            return "Unknown";
    }
}

CImVector AreaColor(uint8_t area, uint8_t alpha) {
    switch (area) {
        case NAV_AREA_GROUND:
            return Overlay::Color(0x40, 0xC8, 0x60, alpha);
        case NAV_AREA_GROUND_STEEP:
            return Overlay::Color(0xE8, 0xA0, 0x30, alpha);
        case NAV_AREA_WATER:
            return Overlay::Color(0x30, 0x80, 0xFF, alpha);
        case NAV_AREA_MAGMA_SLIME:
            return Overlay::Color(0xFF, 0x40, 0x30, alpha);
        case NAV_AREA_SHALLOW_LIQUID:
            return Overlay::Color(0x40, 0xE0, 0xE0, alpha);
        default:
            return Overlay::Color(0xA0, 0xA0, 0xA0, alpha);
    }
}

static void FreeMesh() {
    s_tiles.clear();

    if (s_query) {
        dtFreeNavMeshQuery(s_query);
        s_query = nullptr;
    }

    if (s_mesh) {
        dtFreeNavMesh(s_mesh);
        s_mesh = nullptr;
    }
}

bool Open(uint32_t mapId) {
    Close();
    s_mapId = mapId;

    if (Files::Root().empty()) {
        s_error = "No data folder set";
        return false;
    }

    std::vector<uint8_t> data;
    std::string path = Files::MmapParams(mapId);

    if (!Files::Read(path, data)) {
        s_error = "No " + path;
        return false;
    }

    dtNavMeshParams params;

    if (data.size() < sizeof(params)) {
        s_error = path + " is too short";
        return false;
    }

    memcpy(&params, data.data(), sizeof(params));
    s_mesh = dtAllocNavMesh();

    if (!s_mesh || dtStatusFailed(s_mesh->init(&params))) {
        s_error = "dtNavMesh init failed for " + path;
        FreeMesh();
        return false;
    }

    s_query = dtAllocNavMeshQuery();

    if (!s_query || dtStatusFailed(s_query->init(s_mesh, kQueryNodes))) {
        s_error = "dtNavMeshQuery init failed";
        FreeMesh();
        return false;
    }

    s_open = true;
    return true;
}

void Close() {
    FreeMesh();
    s_open = false;
    s_error.clear();
}

bool IsOpen() {
    return s_open;
}

uint32_t MapId() {
    return s_mapId;
}

const std::string& Error() {
    return s_error;
}

uint32_t LoadedTiles() {
    uint32_t count = 0;

    for (const auto& [key, tile] : s_tiles) {
        count += tile.m_ref ? 1 : 0;
    }

    return count;
}

uint32_t MissingTiles() {
    uint32_t count = 0;

    for (const auto& [key, tile] : s_tiles) {
        count += tile.m_missing ? 1 : 0;
    }

    return count;
}

dtNavMesh* Mesh() {
    return s_mesh;
}

dtNavMeshQuery* Query() {
    return s_query;
}

static void BuildTileMesh(const dtMeshTile* tile, Overlay::CellMesh& out) {
    out.Clear();
    const dtMeshHeader* header = tile->header;
    CImVector wall = Overlay::Color(0xFF, 0xFF, 0xFF, 0xC8);
    CImVector portal = Overlay::Color(0xFF, 0xE0, 0x40, 0xA0);
    CImVector inner = Overlay::Color(0x00, 0x00, 0x00, 0x50);
    CImVector link = Overlay::Color(0xFF, 0x40, 0xFF, 0xE0);

    for (int32_t i = 0; i < header->polyCount; i++) {
        const dtPoly* poly = &tile->polys[i];

        if (poly->getType() == DT_POLYTYPE_OFFMESH_CONNECTION) {
            int32_t index = i - header->offMeshBase;

            if (index < 0 || index >= header->offMeshConCount) {
                continue;
            }

            const dtOffMeshConnection* con = &tile->offMeshCons[index];
            C3Vector a = ToWorld(&con->pos[0]);
            C3Vector b = ToWorld(&con->pos[3]);
            float height = std::max(1.5f, C3Vector::Distance(a, b) * 0.15f);
            out.AddLine(a, b, link);

            const int32_t segments = 12;
            C3Vector prev = a;

            for (int32_t s = 1; s <= segments; s++) {
                float t = static_cast<float>(s) / segments;
                C3Vector p(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t + height * 4.0f * t * (1.0f - t));
                out.AddLine(prev, p, link);
                prev = p;
            }

            continue;
        }

        CImVector fill = poly->flags ? AreaColor(poly->getArea(), 0x58) : Overlay::Color(0x60, 0x10, 0x10, 0x70);
        const dtPolyDetail* detail = &tile->detailMeshes[i];

        for (int32_t j = 0; j < detail->triCount; j++) {
            const uint8_t* t = &tile->detailTris[(detail->triBase + j) * 4];
            C3Vector p[3];

            for (int32_t k = 0; k < 3; k++) {
                const float* v = t[k] < poly->vertCount
                    ? &tile->verts[poly->verts[t[k]] * 3]
                    : &tile->detailVerts[(detail->vertBase + t[k] - poly->vertCount) * 3];
                p[k] = ToWorld(v);
                p[k].z += kFillLift;
            }

            out.AddTriangle(p[0], p[1], p[2], fill, static_cast<uint32_t>(i));
        }

        for (int32_t j = 0; j < poly->vertCount; j++) {
            uint16_t neighbour = poly->neis[j];
            CImVector color;

            if (neighbour == 0) {
                color = wall;
            } else if (neighbour & DT_EXT_LINK) {
                color = portal;
            } else if (neighbour - 1 > i) {
                color = inner;
            } else {
                continue;
            }

            C3Vector a = ToWorld(&tile->verts[poly->verts[j] * 3]);
            C3Vector b = ToWorld(&tile->verts[poly->verts[(j + 1) % poly->vertCount] * 3]);
            a.z += kEdgeLift;
            b.z += kEdgeLift;
            out.AddLine(a, b, color);
        }
    }
}

static bool LoadTile(int32_t gx, int32_t gy, Tile& tile) {
    tile.m_missing = true;
    std::vector<uint8_t> data;

    if (!Files::Read(Files::MmapTile(s_mapId, gx, gy), data)) {
        return false;
    }

    MmapTileHeader header;

    if (data.size() < sizeof(header)) {
        return false;
    }

    memcpy(&header, data.data(), sizeof(header));

    if (header.m_magic != kMmapMagic || header.m_dtVersion != DT_NAVMESH_VERSION || header.m_mmapVersion != kMmapVersion
        || header.m_size > data.size() - sizeof(header)) {
        s_error = "Wrong header or version in " + Files::MmapTile(s_mapId, gx, gy);
        return false;
    }

    uint8_t* blob = static_cast<uint8_t*>(dtAlloc(header.m_size, DT_ALLOC_PERM));

    if (!blob) {
        return false;
    }

    memcpy(blob, data.data() + sizeof(header), header.m_size);
    dtTileRef ref = 0;

    if (dtStatusFailed(s_mesh->addTile(blob, static_cast<int32_t>(header.m_size), DT_TILE_FREE_DATA, 0, &ref))) {
        dtFree(blob);
        s_error = "addTile failed for " + Files::MmapTile(s_mapId, gx, gy);
        return false;
    }

    tile.m_ref = ref;
    tile.m_missing = false;
    BuildTileMesh(s_mesh->getTileByRef(ref), tile.m_mesh);
    return true;
}

void Stream(const C3Vector& center, int32_t range) {
    if (!s_open) {
        return;
    }

    int32_t cx = Files::GridX(center.x);
    int32_t cy = Files::GridY(center.y);
    int32_t bestX = -1;
    int32_t bestY = -1;
    int32_t bestDistance = 0x7FFFFFFF;

    for (int32_t gx = cx - range; gx <= cx + range; gx++) {
        for (int32_t gy = cy - range; gy <= cy + range; gy++) {
            if (gx < 0 || gx > 63 || gy < 0 || gy > 63 || s_tiles.count(TileKey(gx, gy))) {
                continue;
            }

            int32_t distance = (gx - cx) * (gx - cx) + (gy - cy) * (gy - cy);

            if (distance < bestDistance) {
                bestDistance = distance;
                bestX = gx;
                bestY = gy;
            }
        }
    }

    if (bestX >= 0) {
        LoadTile(bestX, bestY, s_tiles[TileKey(bestX, bestY)]);
    }
}

void Reload() {
    uint32_t mapId = s_mapId;
    Open(mapId);
}

void DropTile(int32_t gx, int32_t gy) {
    auto it = s_tiles.find(TileKey(gx, gy));

    if (it == s_tiles.end()) {
        return;
    }

    if (it->second.m_ref && s_mesh) {
        s_mesh->removeTile(it->second.m_ref, nullptr, nullptr);
    }

    s_tiles.erase(it);
}

void Draw(const C3Vector& center, const DrawOptions& options) {
    if (!s_open || (!options.m_polys && !options.m_edges)) {
        return;
    }

    for (const auto& [key, tile] : s_tiles) {
        if (tile.m_ref) {
            tile.m_mesh.Draw(center, options.m_radius, options.m_polys, options.m_edges);
        }
    }
}

void DrawPoly(dtPolyRef ref, CImVector color) {
    const dtMeshTile* tile = nullptr;
    const dtPoly* poly = nullptr;

    if (!s_mesh || dtStatusFailed(s_mesh->getTileAndPolyByRef(ref, &tile, &poly))) {
        return;
    }

    uint32_t index = static_cast<uint32_t>(poly - tile->polys);

    if (poly->getType() == DT_POLYTYPE_OFFMESH_CONNECTION) {
        int32_t con = static_cast<int32_t>(index) - tile->header->offMeshBase;

        if (con >= 0 && con < tile->header->offMeshConCount) {
            const dtOffMeshConnection* link = &tile->offMeshCons[con];
            Overlay::Arc(ToWorld(&link->pos[0]), ToWorld(&link->pos[3]), 2.0f, color);
        }

        return;
    }

    const dtPolyDetail* detail = &tile->detailMeshes[index];

    for (int32_t j = 0; j < detail->triCount; j++) {
        const uint8_t* t = &tile->detailTris[(detail->triBase + j) * 4];
        C3Vector p[3];

        for (int32_t k = 0; k < 3; k++) {
            const float* v = t[k] < poly->vertCount
                ? &tile->verts[poly->verts[t[k]] * 3]
                : &tile->detailVerts[(detail->vertBase + t[k] - poly->vertCount) * 3];
            p[k] = ToWorld(v);
            p[k].z += kFillLift * 2.0f;
        }

        Overlay::Triangle(p[0], p[1], p[2], color);
    }
}

bool Describe(dtPolyRef ref, PolyInfo& info) {
    const dtMeshTile* tile = nullptr;
    const dtPoly* poly = nullptr;

    if (!s_mesh || !ref || dtStatusFailed(s_mesh->getTileAndPolyByRef(ref, &tile, &poly))) {
        return false;
    }

    info.m_ref = ref;
    info.m_area = poly->getArea();
    info.m_flags = poly->flags;
    info.m_tileX = tile->header->x;
    info.m_tileY = tile->header->y;
    info.m_index = static_cast<uint32_t>(poly - tile->polys);
    info.m_vertCount = poly->vertCount;
    info.m_offMesh = poly->getType() == DT_POLYTYPE_OFFMESH_CONNECTION;
    return true;
}

bool Pick(const C3Vector& start, const C3Vector& dir, float& distance, PolyInfo& info) {
    if (!s_open) {
        return false;
    }

    bool hit = false;

    for (const auto& [key, tile] : s_tiles) {
        uint32_t index;

        if (!tile.m_ref || !tile.m_mesh.Pick(start, dir, distance, index)) {
            continue;
        }

        const dtMeshTile* meshTile = s_mesh->getTileByRef(tile.m_ref);

        if (meshTile && Describe(s_mesh->getPolyRefBase(meshTile) | static_cast<dtPolyRef>(index), info)) {
            hit = true;
        }
    }

    if (hit) {
        info.m_hit = C3Vector(start.x + dir.x * distance, start.y + dir.y * distance, start.z + dir.z * distance - kFillLift);
    }

    return hit;
}

static void AppendNearest(std::string& out, const char* label, const C3Vector& position) {
    static const float kExtents[3][3] = { { 3.0f, 5.0f, 3.0f }, { 3.0f, 50.0f, 3.0f }, { 50.0f, 500.0f, 50.0f } };
    Files::Appendf(out, "nearest poly to %s (%.2f, %.2f, %.2f):\n", label, position.x, position.y, position.z);

    if (!s_query) {
        out += "  no query, navmesh not open\n";
        return;
    }

    dtQueryFilter filter;
    filter.setIncludeFlags(0xFFFF);
    filter.setExcludeFlags(0);
    float nav[3];
    ToNav(position, nav);

    for (const auto& extents : kExtents) {
        dtPolyRef ref = 0;
        float nearest[3] = {};
        dtStatus status = s_query->findNearestPoly(nav, extents, &filter, &ref, nearest);
        Files::Appendf(out, "  extents %.0f,%.0f,%.0f: ", extents[0], extents[1], extents[2]);

        if (dtStatusFailed(status)) {
            Files::Appendf(out, "query failed 0x%X\n", status);
            continue;
        }

        PolyInfo info;

        if (!ref || !Describe(ref, info)) {
            out += "none\n";
            continue;
        }

        C3Vector point = ToWorld(nearest);
        Files::Appendf(out, "ref 0x%llX tile %d,%d poly %u area %u flags 0x%02X at (%.2f, %.2f, %.2f), %.2f yd away\n",
            static_cast<unsigned long long>(ref), info.m_tileX, info.m_tileY, info.m_index, info.m_area, info.m_flags,
            point.x, point.y, point.z, C3Vector::Distance(point, position));
    }
}

static void AppendTile(std::string& out, int32_t gx, int32_t gy, const C3Vector& center, float radius) {
    std::string path = Files::MmapTile(s_mapId, gx, gy);
    int64_t size = Files::Size(path);
    Files::Appendf(out, "tile %d,%d %s: ", gx, gy, path.c_str());

    if (size < 0) {
        out += "no file";
    } else {
        Files::Appendf(out, "%lld bytes", static_cast<long long>(size));
    }

    auto it = s_tiles.find(TileKey(gx, gy));

    if (it == s_tiles.end()) {
        out += ", not loaded yet\n";
    } else if (it->second.m_ref) {
        Overlay::CellMesh::Stats stats = it->second.m_mesh.Measure(center, radius);
        Files::Appendf(out, ", loaded, mesh %u tris %u lines in %u cells (%u in reach, nearest %.0f yd, z %.1f..%.1f)\n",
            stats.m_triangles, stats.m_lines, stats.m_cells, stats.m_cellsInReach, stats.m_nearest, stats.m_minZ, stats.m_maxZ);
    } else {
        out += it->second.m_missing ? ", load failed\n" : ", empty entry\n";
    }

    std::vector<uint8_t> data;

    if (size <= 0 || !Files::Read(path, data)) {
        return;
    }

    MmapTileHeader header = {};
    dtMeshHeader mesh = {};

    if (data.size() < sizeof(header)) {
        out += "  file shorter than the 20 byte header\n";
        return;
    }

    memcpy(&header, data.data(), sizeof(header));
    Files::Appendf(out, "  header magic 0x%08X dtVersion %u mmapVersion %u size %u (file holds %zu) liquids %d\n",
        header.m_magic, header.m_dtVersion, header.m_mmapVersion, header.m_size, data.size() - sizeof(header), header.m_usesLiquids);

    if (data.size() < sizeof(header) + sizeof(mesh)) {
        out += "  no dtMeshHeader after the file header\n";
        return;
    }

    memcpy(&mesh, data.data() + sizeof(header), sizeof(mesh));
    C3Vector low = ToWorld(mesh.bmin);
    C3Vector high = ToWorld(mesh.bmax);
    Files::Appendf(out, "  dtMeshHeader magic 0x%08X version %d x %d y %d layer %d polys %d verts %d detailTris %d offMesh %d\n",
        mesh.magic, mesh.version, mesh.x, mesh.y, mesh.layer, mesh.polyCount, mesh.vertCount, mesh.detailTriCount, mesh.offMeshConCount);
    Files::Appendf(out, "  world bounds x %.1f..%.1f y %.1f..%.1f z %.1f..%.1f\n",
        std::min(low.x, high.x), std::max(low.x, high.x), std::min(low.y, high.y), std::max(low.y, high.y), low.z, high.z);
}

void AppendDebug(std::string& out, const C3Vector& center, const C3Vector* player, float radius) {
    out += "\n[mmaps]\n";
    std::string paramsPath = Files::MmapParams(s_mapId);
    Files::Appendf(out, "params %s: %lld bytes\n", paramsPath.c_str(), static_cast<long long>(Files::Size(paramsPath)));
    Files::Appendf(out, "open %s, error \"%s\"\n", s_open ? "yes" : "no", s_error.c_str());

    if (s_mesh) {
        const dtNavMeshParams* params = s_mesh->getParams();
        C3Vector origin = ToWorld(params->orig);
        Files::Appendf(out, "orig nav (%.2f, %.2f, %.2f) world (%.2f, %.2f, %.2f) tile %.2f x %.2f maxTiles %d maxPolys %d\n",
            params->orig[0], params->orig[1], params->orig[2], origin.x, origin.y, origin.z, params->tileWidth, params->tileHeight,
            params->maxTiles, params->maxPolys);

        float nav[3];
        ToNav(center, nav);
        int32_t tx = 0;
        int32_t ty = 0;
        s_mesh->calcTileLoc(nav, &tx, &ty);
        Files::Appendf(out, "camera falls in detour tile %d,%d, %s\n", tx, ty, s_mesh->getTileAt(tx, ty, 0) ? "loaded" : "not loaded");
    }

    Files::Appendf(out, "tile entries %zu, loaded %u, failed %u\n", s_tiles.size(), LoadedTiles(), MissingTiles());
    int32_t cx = Files::GridX(center.x);
    int32_t cy = Files::GridY(center.y);

    for (int32_t gx = cx - 1; gx <= cx + 1; gx++) {
        for (int32_t gy = cy - 1; gy <= cy + 1; gy++) {
            AppendTile(out, gx, gy, center, radius);
        }
    }

    AppendNearest(out, "camera", center);

    if (player) {
        AppendNearest(out, "character", *player);
    }
}

}
