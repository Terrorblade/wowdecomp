#include "HoT/Editor/Collision/VMapStore.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <set>
#include <unordered_map>
#include <vector>
#include "HoT/Editor/Collision/CollisionFiles.h"
#include "HoT/Editor/Collision/Overlay.h"

namespace HoT::Editor::Collision::VMap {

static const char kMagic[] = "VMAP_4.8";
static const uint32_t MOD_M2 = 0x1;
static const uint32_t MOD_HAS_BOUND = 0x4;
static const uint32_t kGlobalTile = 0xFFFFFFFF;
static const float kPi = 3.14159265358979f;
// Recast's walkable slope limits as the mmaps generator sets them, 50 degrees for ground and 70 for steep ground.
static const float kWalkableCos = 0.64278761f;
static const float kSteepCos = 0.34202014f;

struct Spawn {
    uint32_t m_flags = 0;
    uint16_t m_adtId = 0;
    uint32_t m_id = 0;
    C3Vector m_position;
    C3Vector m_rotation;
    float m_scale = 1.0f;
    C3Vector m_boundLow;
    C3Vector m_boundHigh;
    std::string m_name;
    uint32_t m_treeIndex = 0;
    uint32_t m_triangles = 0;
};

struct Liquid {
    uint32_t m_tilesX = 0;
    uint32_t m_tilesY = 0;
    C3Vector m_corner;
    uint32_t m_type = 0;
    std::vector<float> m_heights;
    std::vector<uint8_t> m_flags;
};

struct Group {
    std::vector<C3Vector> m_vertices;
    std::vector<uint32_t> m_indices;
    Liquid m_liquid;
};

struct Model {
    bool m_loaded = false;
    std::vector<Group> m_groups;
};

struct Tile {
    int32_t m_x = 0;
    int32_t m_y = 0;
    bool m_present = false;
    std::vector<Spawn> m_spawns;
    Overlay::CellMesh m_mesh;
};

static uint32_t s_mapId = 0;
static bool s_open = false;
static bool s_tiled = true;
static std::string s_error;
static uint32_t s_treeCount = 0;
static std::map<uint32_t, Tile> s_tiles;
static std::unordered_map<std::string, std::shared_ptr<Model>> s_models;
static std::set<uint32_t> s_builtTree;
static bool s_wire = false;
static int32_t s_colorMode = COLOR_KIND;

static uint32_t TileKey(int32_t gx, int32_t gy) {
    return (static_cast<uint32_t>(gx) << 16) | static_cast<uint32_t>(gy);
}

static bool ReadBihCount(Files::Reader& reader, uint32_t& count) {
    float bounds[6];
    uint32_t treeSize = 0;
    std::vector<uint8_t> skip;

    if (!reader.Bytes(bounds, sizeof(bounds)) || !reader.Get(treeSize) || treeSize > reader.Remaining() / 4) {
        return false;
    }

    skip.resize(treeSize * 4);

    if (!reader.Bytes(skip.data(), skip.size()) || !reader.Get(count) || count > reader.Remaining() / 4) {
        return false;
    }

    skip.resize(count * 4);
    return reader.Bytes(skip.data(), skip.size());
}

static bool SkipBih(Files::Reader& reader) {
    uint32_t count = 0;
    return ReadBihCount(reader, count);
}

static bool ReadSpawn(Files::Reader& reader, Spawn& spawn) {
    uint32_t nameLength = 0;

    if (!reader.Get(spawn.m_flags) || !reader.Get(spawn.m_adtId) || !reader.Get(spawn.m_id) || !reader.Bytes(&spawn.m_position, 12)
        || !reader.Bytes(&spawn.m_rotation, 12) || !reader.Get(spawn.m_scale)) {
        return false;
    }

    if ((spawn.m_flags & MOD_HAS_BOUND) && (!reader.Bytes(&spawn.m_boundLow, 12) || !reader.Bytes(&spawn.m_boundHigh, 12))) {
        return false;
    }

    if (!reader.Get(nameLength) || nameLength > 500 || nameLength > reader.Remaining()) {
        return false;
    }

    spawn.m_name.resize(nameLength);
    return nameLength == 0 || reader.Bytes(spawn.m_name.data(), nameLength);
}

static bool ReadGroup(Files::Reader& reader, Group& group) {
    float bounds[6];
    uint32_t mogpFlags = 0;
    uint32_t groupId = 0;
    uint32_t chunkSize = 0;
    uint32_t count = 0;

    if (!reader.Bytes(bounds, sizeof(bounds)) || !reader.Get(mogpFlags) || !reader.Get(groupId)) {
        return false;
    }

    if (!reader.Tag("VERT", 4) || !reader.Get(chunkSize) || !reader.Get(count)) {
        return false;
    }

    // A group without collision geometry ends after its vertex count.
    if (!count) {
        return true;
    }

    if (count > reader.Remaining() / 12) {
        return false;
    }

    group.m_vertices.resize(count);

    if (!reader.Bytes(group.m_vertices.data(), count * 12)) {
        return false;
    }

    if (!reader.Tag("TRIM", 4) || !reader.Get(chunkSize) || !reader.Get(count) || count > reader.Remaining() / 12) {
        return false;
    }

    group.m_indices.resize(count * 3);

    if (!reader.Bytes(group.m_indices.data(), count * 12)) {
        return false;
    }

    for (uint32_t index : group.m_indices) {
        if (index >= group.m_vertices.size()) {
            return false;
        }
    }

    if (!reader.Tag("MBIH", 4) || !SkipBih(reader)) {
        return false;
    }

    if (!reader.Tag("LIQU", 4) || !reader.Get(chunkSize) || chunkSize > reader.Remaining()) {
        return false;
    }

    if (chunkSize == 0) {
        return true;
    }

    size_t end = reader.Offset() + chunkSize;
    Liquid& liquid = group.m_liquid;

    if (!reader.Get(liquid.m_tilesX) || !reader.Get(liquid.m_tilesY) || !reader.Bytes(&liquid.m_corner, 12) || !reader.Get(liquid.m_type)) {
        return false;
    }

    if (liquid.m_tilesX && liquid.m_tilesY && liquid.m_tilesX < 4096 && liquid.m_tilesY < 4096) {
        liquid.m_heights.resize((liquid.m_tilesX + 1) * (liquid.m_tilesY + 1));
        liquid.m_flags.resize(liquid.m_tilesX * liquid.m_tilesY);

        if (!reader.Bytes(liquid.m_heights.data(), liquid.m_heights.size() * 4) || !reader.Bytes(liquid.m_flags.data(), liquid.m_flags.size())) {
            return false;
        }
    } else {
        liquid = Liquid();
    }

    std::vector<uint8_t> rest(end > reader.Offset() ? end - reader.Offset() : 0);
    return rest.empty() || reader.Bytes(rest.data(), rest.size());
}

static void ParseModel(const std::string& path, Model& model) {
    std::vector<uint8_t> data;

    if (!Files::Read(path, data)) {
        return;
    }

    Files::Reader reader(data.data(), data.size());
    uint32_t chunkSize = 0;
    uint32_t rootId = 0;
    uint32_t count = 0;

    if (!reader.Tag(kMagic, 8) || !reader.Tag("WMOD", 4) || !reader.Get(chunkSize) || !reader.Get(rootId)) {
        return;
    }

    if (reader.Tag("GMOD", 4)) {
        if (!reader.Get(count) || count > 100000) {
            return;
        }

        model.m_groups.resize(count);

        for (Group& group : model.m_groups) {
            if (!ReadGroup(reader, group)) {
                model.m_groups.clear();
                return;
            }
        }
    }

    model.m_loaded = true;
}

static std::shared_ptr<Model> LoadModel(const std::string& name) {
    auto found = s_models.find(name);

    if (found != s_models.end()) {
        return found->second;
    }

    auto model = std::make_shared<Model>();
    s_models[name] = model;
    ParseModel(Files::VmapModel(name), *model);
    return model;
}

struct Matrix3 {
    float m[3][3];
};

static Matrix3 Multiply(const Matrix3& a, const Matrix3& b) {
    Matrix3 out;

    for (int32_t r = 0; r < 3; r++) {
        for (int32_t c = 0; c < 3; c++) {
            out.m[r][c] = a.m[r][0] * b.m[0][c] + a.m[r][1] * b.m[1][c] + a.m[r][2] * b.m[2][c];
        }
    }

    return out;
}

// G3D Matrix3::fromEulerAnglesXYZ.
static Matrix3 EulerXYZ(float x, float y, float z) {
    float cx = cosf(x), sx = sinf(x);
    float cy = cosf(y), sy = sinf(y);
    float cz = cosf(z), sz = sinf(z);
    Matrix3 mx = { { { 1.0f, 0.0f, 0.0f }, { 0.0f, cx, -sx }, { 0.0f, sx, cx } } };
    Matrix3 my = { { { cy, 0.0f, sy }, { 0.0f, 1.0f, 0.0f }, { -sy, 0.0f, cy } } };
    Matrix3 mz = { { { cz, -sz, 0.0f }, { sz, cz, 0.0f }, { 0.0f, 0.0f, 1.0f } } };
    return Multiply(mx, Multiply(my, mz));
}

// The mmaps generator's TerrainBuilder::loadVMap transform, row vector times rotation, scale, offset, then mirrored.
struct SpawnTransform {
    Matrix3 m_rotation;
    float m_scale;
    C3Vector m_offset;

    explicit SpawnTransform(const Spawn& spawn) {
        this->m_rotation = EulerXYZ(kPi * spawn.m_rotation.z / -180.0f, kPi * spawn.m_rotation.x / -180.0f, kPi * spawn.m_rotation.y / -180.0f);
        this->m_scale = spawn.m_scale;
        this->m_offset = C3Vector(spawn.m_position.x - Files::kMapHalfSize, spawn.m_position.y - Files::kMapHalfSize, spawn.m_position.z);
    }

    C3Vector Apply(const C3Vector& v) const {
        const float(*r)[3] = this->m_rotation.m;
        float x = v.x * r[0][0] + v.y * r[1][0] + v.z * r[2][0];
        float y = v.x * r[0][1] + v.y * r[1][1] + v.z * r[2][1];
        float z = v.x * r[0][2] + v.y * r[1][2] + v.z * r[2][2];
        return C3Vector(-(x * this->m_scale + this->m_offset.x), -(y * this->m_scale + this->m_offset.y), z * this->m_scale + this->m_offset.z);
    }
};

C3Vector SpawnWorldPosition(const C3Vector& internal) {
    return C3Vector(Files::kMapHalfSize - internal.x, Files::kMapHalfSize - internal.y, internal.z);
}

static bool IsM2Name(const std::string& name) {
    return name.find(".m2") != std::string::npos || name.find(".M2") != std::string::npos;
}

static CImVector FaceColor(const Spawn& spawn, const C3Vector& a, const C3Vector& b, const C3Vector& c) {
    C3Vector normal = C3Vector::Cross(C3Vector(b.x - a.x, b.y - a.y, b.z - a.z), C3Vector(c.x - a.x, c.y - a.y, c.z - a.z));
    float length = sqrtf(normal.x * normal.x + normal.y * normal.y + normal.z * normal.z);
    float nz = length > 1.0e-6f ? normal.z / length : 0.0f;

    if (s_colorMode == COLOR_SLOPE) {
        if (nz > kWalkableCos) {
            return Overlay::Color(0x50, 0xD0, 0x60, 0x78);
        }

        if (nz > kSteepCos) {
            return Overlay::Color(0xE8, 0xA0, 0x30, 0x78);
        }

        return Overlay::Color(0xD0, 0x40, 0x40, 0x60);
    }

    float shade = 0.35f + 0.65f * fabsf(nz);
    bool m2 = (spawn.m_flags & MOD_M2) != 0;
    float r = m2 ? 240.0f : 150.0f;
    float g = m2 ? 150.0f : 120.0f;
    float bl = m2 ? 70.0f : 230.0f;
    return Overlay::Color(static_cast<uint8_t>(r * shade), static_cast<uint8_t>(g * shade), static_cast<uint8_t>(bl * shade), 0x70);
}

static void BuildSpawn(Spawn& spawn, uint32_t index, Overlay::CellMesh& out) {
    std::shared_ptr<Model> model = LoadModel(spawn.m_name);
    spawn.m_triangles = 0;

    if (!model->m_loaded) {
        return;
    }

    SpawnTransform transform(spawn);
    bool flip = IsM2Name(spawn.m_name);
    CImVector wire = Overlay::Color(0x00, 0x00, 0x00, 0x70);
    std::vector<C3Vector> world;

    for (const Group& group : model->m_groups) {
        world.resize(group.m_vertices.size());

        for (size_t i = 0; i < group.m_vertices.size(); i++) {
            world[i] = transform.Apply(group.m_vertices[i]);
        }

        for (size_t i = 0; i + 2 < group.m_indices.size(); i += 3) {
            const C3Vector& a = world[group.m_indices[flip ? i + 2 : i]];
            const C3Vector& b = world[group.m_indices[i + 1]];
            const C3Vector& c = world[group.m_indices[flip ? i : i + 2]];
            out.AddTriangle(a, b, c, FaceColor(spawn, a, b, c), index);

            if (s_wire) {
                out.AddLine(a, b, wire);
                out.AddLine(b, c, wire);
                out.AddLine(c, a, wire);
            }

            spawn.m_triangles++;
        }
    }
}

static void BuildTile(Tile& tile) {
    tile.m_mesh.Clear();

    for (uint32_t i = 0; i < tile.m_spawns.size(); i++) {
        Spawn& spawn = tile.m_spawns[i];

        // A spawn crossing tile borders is listed by every tile it touches, only the first loaded one draws it.
        if (!s_builtTree.insert(spawn.m_treeIndex).second) {
            continue;
        }

        BuildSpawn(spawn, i, tile.m_mesh);
    }
}

static void RebuildAll() {
    s_builtTree.clear();

    for (auto& [key, tile] : s_tiles) {
        BuildTile(tile);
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
    std::string path = Files::VmapTree(mapId);

    if (!Files::Read(path, data)) {
        s_error = "No " + path;
        return false;
    }

    Files::Reader reader(data.data(), data.size());
    char tiled = 0;

    if (!reader.Tag(kMagic, 8) || !reader.Get(tiled) || !reader.Tag("NODE", 4) || !ReadBihCount(reader, s_treeCount) || !reader.Tag("GOBJ", 4)) {
        s_error = "Wrong header or version in " + path;
        return false;
    }

    s_tiled = tiled != 0;
    s_open = true;

    if (!s_tiled) {
        Tile& tile = s_tiles[kGlobalTile];
        tile.m_present = true;
        Spawn spawn;

        if (ReadSpawn(reader, spawn)) {
            tile.m_spawns.push_back(spawn);
        }

        BuildTile(tile);
    }

    return true;
}

void Close() {
    s_tiles.clear();
    s_models.clear();
    s_builtTree.clear();
    s_open = false;
    s_error.clear();
    s_treeCount = 0;
}

bool IsOpen() {
    return s_open;
}

const std::string& Error() {
    return s_error;
}

uint32_t LoadedTiles() {
    uint32_t count = 0;

    for (const auto& [key, tile] : s_tiles) {
        count += tile.m_present ? 1 : 0;
    }

    return count;
}

uint32_t SpawnCount() {
    return static_cast<uint32_t>(s_builtTree.size());
}

uint32_t ModelCount() {
    return static_cast<uint32_t>(s_models.size());
}

uint32_t MissingModels() {
    uint32_t count = 0;

    for (const auto& [name, model] : s_models) {
        count += model->m_loaded ? 0 : 1;
    }

    return count;
}

static void LoadTile(int32_t gx, int32_t gy, Tile& tile) {
    tile.m_x = gx;
    tile.m_y = gy;
    std::vector<uint8_t> data;

    if (!Files::Read(Files::VmapTile(s_mapId, gx, gy), data)) {
        return;
    }

    Files::Reader reader(data.data(), data.size());
    uint32_t count = 0;

    if (!reader.Tag(kMagic, 8) || !reader.Get(count)) {
        s_error = "Wrong header or version in " + Files::VmapTile(s_mapId, gx, gy);
        return;
    }

    tile.m_present = true;

    for (uint32_t i = 0; i < count; i++) {
        Spawn spawn;

        if (!ReadSpawn(reader, spawn) || !reader.Get(spawn.m_treeIndex)) {
            s_error = "Truncated " + Files::VmapTile(s_mapId, gx, gy);
            break;
        }

        tile.m_spawns.push_back(spawn);
    }

    BuildTile(tile);
}

void Stream(const C3Vector& center, int32_t range) {
    if (!s_open || !s_tiled) {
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

void SetBuildOptions(bool wire, int32_t colorMode) {
    if (wire == s_wire && colorMode == s_colorMode) {
        return;
    }

    s_wire = wire;
    s_colorMode = colorMode;
    RebuildAll();
}

void Draw(const C3Vector& center, const DrawOptions& options) {
    if (!s_open || (!options.m_fill && !options.m_wire)) {
        return;
    }

    for (const auto& [key, tile] : s_tiles) {
        tile.m_mesh.Draw(center, options.m_radius, options.m_fill, options.m_wire);
    }
}

bool Pick(const C3Vector& start, const C3Vector& dir, float& distance, SpawnInfo& info) {
    if (!s_open) {
        return false;
    }

    const Tile* hitTile = nullptr;
    uint32_t hitIndex = 0;

    for (const auto& [key, tile] : s_tiles) {
        uint32_t index;

        if (tile.m_mesh.Pick(start, dir, distance, index)) {
            hitTile = &tile;
            hitIndex = index;
        }
    }

    if (!hitTile || hitIndex >= hitTile->m_spawns.size()) {
        return false;
    }

    const Spawn& spawn = hitTile->m_spawns[hitIndex];
    info.m_tileX = hitTile->m_x;
    info.m_tileY = hitTile->m_y;
    info.m_index = hitIndex;
    info.m_id = spawn.m_id;
    info.m_flags = spawn.m_flags;
    info.m_adtId = spawn.m_adtId;
    info.m_treeIndex = spawn.m_treeIndex;
    info.m_triangles = spawn.m_triangles;
    info.m_m2 = (spawn.m_flags & MOD_M2) != 0;
    info.m_name = spawn.m_name;
    info.m_position = spawn.m_position;
    info.m_rotation = spawn.m_rotation;
    info.m_scale = spawn.m_scale;
    info.m_modelMissing = !LoadModel(spawn.m_name)->m_loaded;
    info.m_hit = C3Vector(start.x + dir.x * distance, start.y + dir.y * distance, start.z + dir.z * distance);
    return true;
}

void DrawSpawn(int32_t tileX, int32_t tileY, uint32_t index, CImVector color) {
    auto found = s_tiles.find(s_tiled ? TileKey(tileX, tileY) : kGlobalTile);

    if (found != s_tiles.end()) {
        found->second.m_mesh.DrawId(index, color);
    }
}

static void AppendTile(std::string& out, int32_t gx, int32_t gy, const C3Vector& center, float radius) {
    std::string path = Files::VmapTile(s_mapId, gx, gy);
    int64_t size = Files::Size(path);
    Files::Appendf(out, "tile %d,%d %s: ", gx, gy, path.c_str());

    if (size < 0) {
        out += "no file";
    } else {
        Files::Appendf(out, "%lld bytes", static_cast<long long>(size));
        std::vector<uint8_t> data;
        uint32_t count = 0;

        if (Files::Read(path, data)) {
            Files::Reader reader(data.data(), data.size());
            bool valid = reader.Tag(kMagic, 8) && reader.Get(count);
            Files::Appendf(out, valid ? ", %u spawns in file" : ", bad header", count);
        }
    }

    auto it = s_tiles.find(TileKey(gx, gy));

    if (it == s_tiles.end()) {
        out += ", not loaded yet\n";
        return;
    }

    if (!it->second.m_present) {
        out += ", tried, nothing loaded\n";
        return;
    }

    Overlay::CellMesh::Stats stats = it->second.m_mesh.Measure(center, radius);
    Files::Appendf(out, ", loaded %zu spawns, mesh %u tris in %u cells (%u in reach, nearest %.0f yd, z %.1f..%.1f)\n",
        it->second.m_spawns.size(), stats.m_triangles, stats.m_cells, stats.m_cellsInReach, stats.m_nearest, stats.m_minZ, stats.m_maxZ);
}

void AppendDebug(std::string& out, const C3Vector& center, float radius) {
    out += "\n[vmaps]\n";
    std::string treePath = Files::VmapTree(s_mapId);
    Files::Appendf(out, "tree %s: %lld bytes\n", treePath.c_str(), static_cast<long long>(Files::Size(treePath)));
    Files::Appendf(out, "open %s, tiled %s, tree spawns %u, error \"%s\"\n", s_open ? "yes" : "no", s_tiled ? "yes" : "no", s_treeCount,
        s_error.c_str());
    Files::Appendf(out, "tile entries %zu, loaded %u, spawns built %u, models %u (%u missing)\n", s_tiles.size(), LoadedTiles(), SpawnCount(),
        ModelCount(), MissingModels());

    if (!s_tiled) {
        auto it = s_tiles.find(kGlobalTile);

        if (it != s_tiles.end()) {
            Overlay::CellMesh::Stats stats = it->second.m_mesh.Measure(center, radius);
            Files::Appendf(out, "global model: %zu spawns, mesh %u tris, nearest cell %.0f yd\n", it->second.m_spawns.size(), stats.m_triangles,
                stats.m_nearest);
        }
    } else {
        int32_t cx = Files::GridX(center.x);
        int32_t cy = Files::GridY(center.y);

        for (int32_t gx = cx - 1; gx <= cx + 1; gx++) {
            for (int32_t gy = cy - 1; gy <= cy + 1; gy++) {
                AppendTile(out, gx, gy, center, radius);
            }
        }
    }

    uint32_t listed = 0;

    for (const auto& [name, model] : s_models) {
        if (model->m_loaded) {
            continue;
        }

        if (listed++ == 20) {
            out += "  ...\n";
            break;
        }

        std::string path = Files::VmapModel(name);
        Files::Appendf(out, "missing model %s (%s)\n", path.c_str(), Files::Exists(path) ? "file exists, failed to parse" : "no file");
    }
}

static void AppendNav(std::vector<float>& out, const C3Vector& world) {
    out.push_back(world.y);
    out.push_back(world.z);
    out.push_back(world.x);
}

static void AppendLiquid(const Liquid& liquid, const SpawnTransform& transform, uint8_t area, TileGeometry& out) {
    static const float kGridPart = 533.3333f / 128.0f;
    uint32_t vertsX = liquid.m_tilesX + 1;
    uint32_t vertsY = liquid.m_tilesY + 1;
    int32_t offset = static_cast<int32_t>(out.m_liquidVerts.size() / 3);

    for (uint32_t x = 0; x < vertsX; x++) {
        for (uint32_t y = 0; y < vertsY; y++) {
            C3Vector vert(liquid.m_corner.x + x * kGridPart, liquid.m_corner.y + y * kGridPart, liquid.m_heights[y * vertsX + x]);
            AppendNav(out.m_liquidVerts, transform.Apply(vert));
        }
    }

    for (uint32_t x = 0; x < liquid.m_tilesX; x++) {
        for (uint32_t y = 0; y < liquid.m_tilesY; y++) {
            if ((liquid.m_flags[x + y * liquid.m_tilesX] & 0x0F) == 0x0F) {
                continue;
            }

            int32_t square = static_cast<int32_t>(x * liquid.m_tilesY + y);
            int32_t idx1 = square + static_cast<int32_t>(x);
            int32_t idx2 = square + 1 + static_cast<int32_t>(x);
            int32_t idx3 = square + static_cast<int32_t>(liquid.m_tilesY) + 2 + static_cast<int32_t>(x);
            int32_t idx4 = square + static_cast<int32_t>(liquid.m_tilesY) + 1 + static_cast<int32_t>(x);
            int32_t tris[6] = { idx2, idx1, idx3, idx3, idx1, idx4 };

            for (int32_t index : tris) {
                out.m_liquidTris.push_back(index + offset);
            }

            out.m_liquidAreas.push_back(area);
            out.m_liquidAreas.push_back(area);
        }
    }
}

bool CollectTileGeometry(const std::string& root, uint32_t mapId, int32_t gx, int32_t gy, const std::unordered_map<uint32_t, uint8_t>& liquidAreas,
    TileGeometry& out, std::string& error) {
    std::vector<uint8_t> data;
    std::string treePath = Files::VmapTree(root, mapId);

    if (!Files::Read(treePath, data)) {
        return true;
    }

    Files::Reader reader(data.data(), data.size());
    char tiled = 0;
    uint32_t treeCount = 0;

    if (!reader.Tag(kMagic, 8) || !reader.Get(tiled) || !reader.Tag("NODE", 4) || !ReadBihCount(reader, treeCount) || !reader.Tag("GOBJ", 4)) {
        error = "Wrong header or version in " + treePath;
        return false;
    }

    std::vector<Spawn> spawns;

    if (!tiled) {
        Spawn spawn;

        if (ReadSpawn(reader, spawn)) {
            spawns.push_back(spawn);
        }
    } else {
        std::string tilePath = Files::VmapTile(root, mapId, gx, gy);

        if (Files::Read(tilePath, data)) {
            Files::Reader tileReader(data.data(), data.size());
            uint32_t count = 0;

            if (!tileReader.Tag(kMagic, 8) || !tileReader.Get(count)) {
                error = "Wrong header or version in " + tilePath;
                return false;
            }

            std::set<uint32_t> seen;

            for (uint32_t i = 0; i < count; i++) {
                Spawn spawn;

                if (!ReadSpawn(tileReader, spawn) || !tileReader.Get(spawn.m_treeIndex)) {
                    error = "Truncated " + tilePath;
                    return false;
                }

                if (seen.insert(spawn.m_treeIndex).second) {
                    spawns.push_back(spawn);
                }
            }
        }
    }

    std::unordered_map<std::string, Model> models;

    for (const Spawn& spawn : spawns) {
        auto found = models.find(spawn.m_name);

        if (found == models.end()) {
            found = models.emplace(spawn.m_name, Model()).first;
            ParseModel(Files::VmapModel(root, spawn.m_name), found->second);
        }

        const Model& model = found->second;

        if (!model.m_loaded) {
            if (!spawn.m_name.empty()) {
                out.m_missingModels.push_back(spawn.m_name);
            }

            continue;
        }

        out.m_spawns++;
        SpawnTransform transform(spawn);
        bool flip = IsM2Name(spawn.m_name);

        for (const Group& group : model.m_groups) {
            int32_t offset = static_cast<int32_t>(out.m_solidVerts.size() / 3);

            for (const C3Vector& vertex : group.m_vertices) {
                AppendNav(out.m_solidVerts, transform.Apply(vertex));
            }

            for (size_t i = 0; i + 2 < group.m_indices.size(); i += 3) {
                out.m_solidTris.push_back(static_cast<int32_t>(group.m_indices[flip ? i + 2 : i]) + offset);
                out.m_solidTris.push_back(static_cast<int32_t>(group.m_indices[i + 1]) + offset);
                out.m_solidTris.push_back(static_cast<int32_t>(group.m_indices[flip ? i : i + 2]) + offset);
            }

            if (!group.m_liquid.m_flags.empty()) {
                auto areaFound = liquidAreas.find(group.m_liquid.m_type);
                AppendLiquid(group.m_liquid, transform, areaFound != liquidAreas.end() ? areaFound->second : 0, out);
            }
        }
    }

    return true;
}

}
