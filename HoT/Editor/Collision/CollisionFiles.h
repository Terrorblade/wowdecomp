#ifndef HOT_EDITOR_COLLISION_COLLISIONFILES_H
#define HOT_EDITOR_COLLISION_COLLISIONFILES_H

#include <cstdint>
#include <string>
#include <vector>

// The local copy of the server data folder (maps, vmaps, mmaps) the collision editor reads and writes.
namespace HoT::Editor::Collision::Files {

static const float kGridSize = 533.33333f;
static const float kMapHalfSize = 32.0f * 533.33333f;

void LoadSettings();
const std::string& Root();
// An empty root goes back to the game folder.
void SetRoot(const std::string& root);

bool Read(const std::string& path, std::vector<uint8_t>& out);
bool Exists(const std::string& path);
// Size in bytes, -1 when the file cannot be opened.
int64_t Size(const std::string& path);

// printf onto the end of a string, for the debug report.
void Appendf(std::string& out, const char* format, ...);

// Server grid of a world position, the gx/gy the server passes to its map, vmap and mmap loaders.
int32_t GridX(float worldX);
int32_t GridY(float worldY);

std::string MmapParams(uint32_t mapId);
std::string MmapTile(uint32_t mapId, int32_t gx, int32_t gy);
std::string VmapTree(uint32_t mapId);
std::string VmapTile(uint32_t mapId, int32_t gx, int32_t gy);
std::string VmapModel(const std::string& name);
std::string MapFile(uint32_t mapId, int32_t gx, int32_t gy);

std::string MmapParams(const std::string& root, uint32_t mapId);
std::string MmapTile(const std::string& root, uint32_t mapId, int32_t gx, int32_t gy);
std::string VmapTree(const std::string& root, uint32_t mapId);
std::string VmapTile(const std::string& root, uint32_t mapId, int32_t gx, int32_t gy);
std::string VmapModel(const std::string& root, const std::string& name);
std::string MapFile(const std::string& root, uint32_t mapId, int32_t gx, int32_t gy);

bool Write(const std::string& path, const void* data, size_t size);

// Bounded little endian reader over a loaded file.
class Reader {
    public:
    Reader(const uint8_t* data, size_t size) : m_data(data), m_size(size) {}

    bool Bytes(void* out, size_t count);
    bool Tag(const char* expected, size_t length);

    template <typename T>
    bool Get(T& out) {
        return this->Bytes(&out, sizeof(T));
    }

    size_t Offset() const { return this->m_offset; }
    size_t Remaining() const { return this->m_size - this->m_offset; }

    private:
    const uint8_t* m_data;
    size_t m_size;
    size_t m_offset = 0;
};

}

#endif
