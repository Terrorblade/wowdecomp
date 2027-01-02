#ifndef WOW_SOURCE_WORLDCLIENT_MAPAREASPLIT_H
#define WOW_SOURCE_WORLDCLIENT_MAPAREASPLIT_H

#include <cstdint>
#include <vector>
#include "WoW/Source/WorldClient/MapArea.h"

class CAsyncObject;
class CTexture;
class CWSoundEmitter;
class SFileImpl;
struct SIffChunk;
struct SMLayer;

struct CMapChunkParts {
    SIffChunk* m_headerChunk;
    float* m_heights;
    uint32_t* m_vertexShading;
    int8_t* m_normals;
    uint8_t* m_shadowMap;
    SMLayer* m_layers;
    uint8_t* m_alpha;
    CWSoundEmitter* m_soundEmitters;
    uint32_t* m_refs;
};

// A terrain tile stored as a root file plus _tex0 and _obj0 siblings, read in place.
class CMapAreaSplit {
    public:
    enum PART : uint32_t {
        PART_ROOT = 0,
        PART_TEX = 1,
        PART_OBJ = 2,
        NUM_PARTS = 3,
    };

    struct Part {
        CMapArea* m_area;
        uint32_t m_index;
        SFileImpl* m_file;
        CAsyncObject* m_asyncObject;
        uint8_t* m_buffer;
        uint32_t m_size;
    };

    // HoT: retail height blend inputs of one terrain texture, h = heightTexture.a * m_scale + m_offset from MTXP and MHID.
    struct HeightTexture {
        uint32_t m_nameOffset;
        uint32_t m_flags;
        float m_scale;
        float m_offset;
        CTexture* m_texture;
        bool m_loaded;
    };

    static CMapAreaSplit* Open(CMapArea* area, const char* fileName);
    static void AsyncCallback(void* param);

    Part m_parts[NUM_PARTS];
    CMapChunkParts m_chunks[256];
    SMChunkInfo m_chunkInfo[256];

    void Queue();
    void Cancel();
    void Release();
    const HeightTexture* GetHeightTexture(int32_t textureId);
    void ReleaseHeightTextures();

    private:
    std::vector<char> m_textureNames;
    std::vector<int32_t> m_textureFlags;
    std::vector<HeightTexture> m_heightTextures;
    std::vector<char> m_heightNames;
    std::vector<char> m_modelNames;
    std::vector<uint32_t> m_modelNameOffsets;
    std::vector<char> m_mapObjNames;
    std::vector<uint32_t> m_mapObjNameOffsets;
    std::vector<uint32_t> m_refs;
    std::vector<std::vector<uint8_t>> m_ownedAlpha;

    void Process();
};

#endif
