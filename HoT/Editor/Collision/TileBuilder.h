#ifndef HOT_EDITOR_COLLISION_TILEBUILDER_H
#define HOT_EDITOR_COLLISION_TILEBUILDER_H

#include <cstdint>
#include <string>

namespace HoT::Editor::Collision::TileBuilder {

struct Result {
    uint32_t m_id = 0;
    uint32_t m_mapId = 0;
    int32_t m_gx = 0;
    int32_t m_gy = 0;
    bool m_ok = false;
    bool m_written = false;
    int32_t m_polys = 0;
    uint32_t m_spawns = 0;
    uint32_t m_missingModels = 0;
    float m_seconds = 0.0f;
    std::string m_message;
};

void Enqueue(uint32_t mapId, int32_t gx, int32_t gy);
void ClearQueue();
bool Busy();
uint32_t Queued();
bool Current(uint32_t& mapId, int32_t& gx, int32_t& gy);

bool Update(Result& finished);
const Result& Last();

}

#endif
