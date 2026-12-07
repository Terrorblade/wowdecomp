#ifndef HOT_EDITOR_COLLISION_OVERLAY_H
#define HOT_EDITOR_COLLISION_OVERLAY_H

#include <cstdint>
#include <unordered_map>
#include <vector>
#include "Engine/Source/Gx/CGxVertexPC.h"
#include "Engine/Source/Tempest/C3Vector.h"
#include "Engine/Source/Tempest/CImVector.h"

// Prebuilt colored geometry bucketed into world cells, drawn and picked only near the camera.
namespace HoT::Editor::Collision::Overlay {

CImVector Color(uint8_t r, uint8_t g, uint8_t b, uint8_t a);

class CellMesh {
    public:
    void Clear();
    bool Empty() const;

    void AddTriangle(const C3Vector& a, const C3Vector& b, const C3Vector& c, CImVector color, uint32_t id);
    void AddLine(const C3Vector& a, const C3Vector& b, CImVector color);

    // Appends every cell within radius of center to the frame batch.
    void Draw(const C3Vector& center, float radius, bool tris, bool lines) const;

    // Nearest triangle hit along the ray, distance is in and out.
    bool Pick(const C3Vector& start, const C3Vector& dir, float& distance, uint32_t& id) const;

    // The triangles carrying one id, for highlights.
    void DrawId(uint32_t id, CImVector color) const;

    struct Stats {
        uint32_t m_triangles = 0;
        uint32_t m_lines = 0;
        uint32_t m_cells = 0;
        uint32_t m_cellsInReach = 0;
        float m_nearest = -1.0f;
        float m_minZ = 0.0f;
        float m_maxZ = 0.0f;
    };

    // What Draw would submit around center, for the debug report.
    Stats Measure(const C3Vector& center, float radius) const;

    private:
    struct Cell {
        std::vector<CGxVertexPC> m_tris;
        std::vector<uint32_t> m_ids;
        std::vector<CGxVertexPC> m_lines;
        float m_minZ = 1.0e9f;
        float m_maxZ = -1.0e9f;
    };

    Cell& CellAt(const C3Vector& p);

    std::unordered_map<uint64_t, Cell> m_cells;
};

// One frame of overlay drawing: Begin, any number of meshes and shapes, then End.
void Begin();
void End(const C3Vector& camera, bool xray);

struct FrameStats {
    uint32_t m_frames = 0;
    uint32_t m_fillVertices = 0;
    uint32_t m_lineVertices = 0;
};

// Totals of the last End call, m_frames counts every End.
const FrameStats& LastFrame();

void Triangle(const C3Vector& a, const C3Vector& b, const C3Vector& c, CImVector color);
void Line(const C3Vector& a, const C3Vector& b, CImVector color);
void Circle(const C3Vector& center, float radius, CImVector color);
void Marker(const C3Vector& p, float size, CImVector color);
void Arc(const C3Vector& a, const C3Vector& b, float height, CImVector color);

bool RayTriangle(const C3Vector& start, const C3Vector& dir, const C3Vector& a, const C3Vector& b, const C3Vector& c, float& t);

}

#endif
