#include "HoT/Editor/Collision/Overlay.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include "Engine/Source/Gx/CGxBuf.h"
#include "Engine/Source/Gx/CGxDevice/CGxDevice.h"
#include "Engine/Source/Gx/Gx.h"
#include "Engine/Source/Tempest/C44Matrix.h"

namespace HoT::Editor::Collision::Overlay {

static const float kCellSize = 32.0f;

static std::vector<CGxVertexPC> s_fill;
static std::vector<CGxVertexPC> s_lines;
static FrameStats s_frameStats;

static int32_t CellIndex(float value) {
    return static_cast<int32_t>(floorf(value / kCellSize));
}

static uint64_t CellKey(int32_t cx, int32_t cy) {
    return (static_cast<uint64_t>(static_cast<uint32_t>(cx)) << 32) | static_cast<uint32_t>(cy);
}

static void KeyToCell(uint64_t key, int32_t& cx, int32_t& cy) {
    cx = static_cast<int32_t>(static_cast<uint32_t>(key >> 32));
    cy = static_cast<int32_t>(static_cast<uint32_t>(key));
}

static void Push(std::vector<CGxVertexPC>& out, const C3Vector& p, CImVector color) {
    CGxVertexPC vertex;
    vertex.p = p;
    vertex.c = color;
    out.push_back(vertex);
}

CImVector Color(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    CImVector color;
    color.r = r;
    color.g = g;
    color.b = b;
    color.a = a;
    GxFormatColor(color);
    return color;
}

bool RayTriangle(const C3Vector& start, const C3Vector& dir, const C3Vector& a, const C3Vector& b, const C3Vector& c, float& t) {
    C3Vector e1(b.x - a.x, b.y - a.y, b.z - a.z);
    C3Vector e2(c.x - a.x, c.y - a.y, c.z - a.z);
    C3Vector p = C3Vector::Cross(dir, e2);
    float det = e1.x * p.x + e1.y * p.y + e1.z * p.z;

    if (fabsf(det) < 1.0e-8f) {
        return false;
    }

    float inv = 1.0f / det;
    C3Vector s(start.x - a.x, start.y - a.y, start.z - a.z);
    float u = (s.x * p.x + s.y * p.y + s.z * p.z) * inv;

    if (u < 0.0f || u > 1.0f) {
        return false;
    }

    C3Vector q = C3Vector::Cross(s, e1);
    float v = (dir.x * q.x + dir.y * q.y + dir.z * q.z) * inv;

    if (v < 0.0f || u + v > 1.0f) {
        return false;
    }

    t = (e2.x * q.x + e2.y * q.y + e2.z * q.z) * inv;
    return t >= 0.0f;
}

// Slab test of the ray against a cell column between minZ and maxZ.
static bool RayHitsCell(const C3Vector& start, const C3Vector& dir, float maxDistance, int32_t cx, int32_t cy, float minZ, float maxZ) {
    float lo[3] = { cx * kCellSize, cy * kCellSize, minZ - 0.5f };
    float hi[3] = { (cx + 1) * kCellSize, (cy + 1) * kCellSize, maxZ + 0.5f };
    float origin[3] = { start.x, start.y, start.z };
    float direction[3] = { dir.x, dir.y, dir.z };
    float tMin = 0.0f;
    float tMax = maxDistance;

    for (int32_t axis = 0; axis < 3; axis++) {
        if (fabsf(direction[axis]) < 1.0e-8f) {
            if (origin[axis] < lo[axis] || origin[axis] > hi[axis]) {
                return false;
            }

            continue;
        }

        float inv = 1.0f / direction[axis];
        float t0 = (lo[axis] - origin[axis]) * inv;
        float t1 = (hi[axis] - origin[axis]) * inv;

        if (t0 > t1) {
            std::swap(t0, t1);
        }

        tMin = std::max(tMin, t0);
        tMax = std::min(tMax, t1);

        if (tMin > tMax) {
            return false;
        }
    }

    return true;
}

void CellMesh::Clear() {
    this->m_cells.clear();
}

bool CellMesh::Empty() const {
    return this->m_cells.empty();
}

CellMesh::Cell& CellMesh::CellAt(const C3Vector& p) {
    return this->m_cells[CellKey(CellIndex(p.x), CellIndex(p.y))];
}

void CellMesh::AddTriangle(const C3Vector& a, const C3Vector& b, const C3Vector& c, CImVector color, uint32_t id) {
    C3Vector center((a.x + b.x + c.x) / 3.0f, (a.y + b.y + c.y) / 3.0f, (a.z + b.z + c.z) / 3.0f);
    Cell& cell = this->CellAt(center);
    Push(cell.m_tris, a, color);
    Push(cell.m_tris, b, color);
    Push(cell.m_tris, c, color);
    cell.m_ids.push_back(id);
    cell.m_minZ = std::min({ cell.m_minZ, a.z, b.z, c.z });
    cell.m_maxZ = std::max({ cell.m_maxZ, a.z, b.z, c.z });
}

void CellMesh::AddLine(const C3Vector& a, const C3Vector& b, CImVector color) {
    C3Vector center((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f, (a.z + b.z) * 0.5f);
    Cell& cell = this->CellAt(center);
    Push(cell.m_lines, a, color);
    Push(cell.m_lines, b, color);
}

void CellMesh::Draw(const C3Vector& center, float radius, bool tris, bool lines) const {
    float reach = radius + kCellSize;

    for (const auto& [key, cell] : this->m_cells) {
        int32_t cx, cy;
        KeyToCell(key, cx, cy);
        float dx = (cx + 0.5f) * kCellSize - center.x;
        float dy = (cy + 0.5f) * kCellSize - center.y;

        if (dx * dx + dy * dy > reach * reach) {
            continue;
        }

        if (tris) {
            s_fill.insert(s_fill.end(), cell.m_tris.begin(), cell.m_tris.end());
        }

        if (lines) {
            s_lines.insert(s_lines.end(), cell.m_lines.begin(), cell.m_lines.end());
        }
    }
}

bool CellMesh::Pick(const C3Vector& start, const C3Vector& dir, float& distance, uint32_t& id) const {
    bool hit = false;

    for (const auto& [key, cell] : this->m_cells) {
        if (cell.m_ids.empty()) {
            continue;
        }

        int32_t cx, cy;
        KeyToCell(key, cx, cy);

        if (!RayHitsCell(start, dir, distance, cx, cy, cell.m_minZ, cell.m_maxZ)) {
            continue;
        }

        for (size_t i = 0; i < cell.m_ids.size(); i++) {
            float t;

            if (RayTriangle(start, dir, cell.m_tris[i * 3].p, cell.m_tris[i * 3 + 1].p, cell.m_tris[i * 3 + 2].p, t) && t < distance) {
                distance = t;
                id = cell.m_ids[i];
                hit = true;
            }
        }
    }

    return hit;
}

void CellMesh::DrawId(uint32_t id, CImVector color) const {
    for (const auto& [key, cell] : this->m_cells) {
        for (size_t i = 0; i < cell.m_ids.size(); i++) {
            if (cell.m_ids[i] != id) {
                continue;
            }

            for (int32_t k = 0; k < 3; k++) {
                C3Vector p = cell.m_tris[i * 3 + k].p;
                p.z += 0.03f;
                Push(s_fill, p, color);
            }
        }
    }
}

CellMesh::Stats CellMesh::Measure(const C3Vector& center, float radius) const {
    Stats stats;
    float reach = radius + kCellSize;
    bool first = true;

    for (const auto& [key, cell] : this->m_cells) {
        int32_t cx, cy;
        KeyToCell(key, cx, cy);
        float dx = (cx + 0.5f) * kCellSize - center.x;
        float dy = (cy + 0.5f) * kCellSize - center.y;
        float distance = sqrtf(dx * dx + dy * dy);
        stats.m_cells++;
        stats.m_triangles += static_cast<uint32_t>(cell.m_ids.size());
        stats.m_lines += static_cast<uint32_t>(cell.m_lines.size() / 2);
        stats.m_cellsInReach += distance <= reach ? 1 : 0;

        if (stats.m_nearest < 0.0f || distance < stats.m_nearest) {
            stats.m_nearest = distance;
        }

        if (!cell.m_ids.empty()) {
            stats.m_minZ = first ? cell.m_minZ : std::min(stats.m_minZ, cell.m_minZ);
            stats.m_maxZ = first ? cell.m_maxZ : std::max(stats.m_maxZ, cell.m_maxZ);
            first = false;
        }
    }

    return stats;
}

const FrameStats& LastFrame() {
    return s_frameStats;
}

void Begin() {
    s_fill.clear();
    s_lines.clear();
}

static void Flush(std::vector<CGxVertexPC>& vertices, EGxPrim prim, uint32_t unit) {
    const uint32_t batchSize = 6000 - 6000 % unit;

    for (size_t start = 0; start < vertices.size(); start += batchSize) {
        uint32_t count = static_cast<uint32_t>(std::min<size_t>(batchSize, vertices.size() - start));
        CGxBuf* buf = g_theGxDevicePtr->BufStream(GxPoolTarget_Vertex, sizeof(CGxVertexPC), count);
        CGxVertexPC* dst = reinterpret_cast<CGxVertexPC*>(g_theGxDevicePtr->BufLock(buf));
        memcpy(dst, &vertices[start], count * sizeof(CGxVertexPC));
        GxBufUnlock(buf, 0);
        GxPrimVertexPtr(buf, GxVBF_PC);

        CGxBatch batch;
        batch.m_primType = prim;
        batch.m_start = 0;
        batch.m_count = count;
        batch.m_minIndex = 0;
        batch.m_maxIndex = count - 1;
        g_theGxDevicePtr->Draw(&batch, 0);
    }

    vertices.clear();
}

void End(const C3Vector& camera, bool xray) {
    s_frameStats.m_frames++;
    s_frameStats.m_fillVertices = static_cast<uint32_t>(s_fill.size());
    s_frameStats.m_lineVertices = static_cast<uint32_t>(s_lines.size());

    if (!g_theGxDevicePtr || (s_fill.empty() && s_lines.empty())) {
        s_fill.clear();
        s_lines.clear();
        return;
    }

    g_theGxDevicePtr->RsPush();
    GxRsSet(GxRs_Fog, 0);
    GxRsSet(GxRs_Lighting, 0);
    GxRsSet(GxRs_VertexShader, nullptr);
    GxRsSet(GxRs_PixelShader, nullptr);
    GxRsSet(GxRs_Texture0, nullptr);
    GxRsSet(GxRs_DepthTest, xray ? 0 : 1);
    GxRsSet(GxRs_DepthWrite, 0);
    GxRsSet(GxRs_Culling, 0);
    GxRsSet(GxRs_BlendingMode, GxBlend_Alpha);

    CImVector transparent;
    GxSceneClear(2, transparent);

    C44Matrix world;
    world.Translate(C3Vector(-camera.x, -camera.y, -camera.z));
    GxXformPush(GxXform_World, world);

    Flush(s_fill, GxPrim_Triangles, 3);
    Flush(s_lines, GxPrim_Lines, 2);

    GxXformPop(GxXform_World);
    g_theGxDevicePtr->RsPop();
}

void Triangle(const C3Vector& a, const C3Vector& b, const C3Vector& c, CImVector color) {
    Push(s_fill, a, color);
    Push(s_fill, b, color);
    Push(s_fill, c, color);
}

void Line(const C3Vector& a, const C3Vector& b, CImVector color) {
    Push(s_lines, a, color);
    Push(s_lines, b, color);
}

void Circle(const C3Vector& center, float radius, CImVector color) {
    const int32_t segments = 16;

    for (int32_t i = 0; i < segments; i++) {
        float a0 = 6.2831853f * i / segments;
        float a1 = 6.2831853f * (i + 1) / segments;
        Line(C3Vector(center.x + cosf(a0) * radius, center.y + sinf(a0) * radius, center.z),
            C3Vector(center.x + cosf(a1) * radius, center.y + sinf(a1) * radius, center.z), color);
    }
}

void Marker(const C3Vector& p, float size, CImVector color) {
    Line(C3Vector(p.x - size, p.y, p.z), C3Vector(p.x + size, p.y, p.z), color);
    Line(C3Vector(p.x, p.y - size, p.z), C3Vector(p.x, p.y + size, p.z), color);
    Line(C3Vector(p.x, p.y, p.z), C3Vector(p.x, p.y, p.z + size * 3.0f), color);
    Circle(p, size, color);
}

void Arc(const C3Vector& a, const C3Vector& b, float height, CImVector color) {
    const int32_t segments = 12;
    C3Vector prev = a;

    for (int32_t i = 1; i <= segments; i++) {
        float t = static_cast<float>(i) / segments;
        C3Vector p(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t + height * 4.0f * t * (1.0f - t));
        Line(prev, p, color);
        prev = p;
    }
}

}
