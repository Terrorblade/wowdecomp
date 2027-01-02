#ifndef HOT_MODELS_MODERNM2_H
#define HOT_MODELS_MODERNM2_H

#include <cstdint>
#include <vector>

class M2Batch;
class M2Data;
class M2SkinProfile;

namespace HoT {
class Module;
}

// Native reading of the modern chunked M2 (MD21), its skins and its external files, called from Model2.
namespace HoT::Models {

class ModernModel;

enum ModernParticleFlags : uint32_t {
    MODERN_PARTICLE_REFRACTION = 0x100000,
    MODERN_PARTICLE_RANDOM_FLIPBOOK_START = 0x200000,
    MODERN_PARTICLE_NO_GLOBAL_SCALE = 0x2000000,
    MODERN_PARTICLE_LOD_IGNORE_DISTANCE = 0x4000000,
    MODERN_PARTICLE_SPIN_ABOUT_EDGE = 0x8000000,
    MODERN_PARTICLE_MULTI_TEXTURE = 0x10000000,
    MODERN_PARTICLE_MODX4 = 0x20000000,
    MODERN_PARTICLE_THREE_COLOR = 0x40000000,
};

// The modern emitter fields the 3.3.5 record has no room for, with EXP2 folded in.
struct ModernParticle {
    uint32_t m_flags = 0;
    uint16_t m_layerTextures[2] = {};
    float m_layerScale[2] = { 1.0f, 1.0f };
    // TXAC projection of layers 1 and 2: 0 quad corner, 1 polar, 2 fisheye, 3 scaled and scrolled corner.
    uint8_t m_layerModes[2] = { 3, 3 };
    float m_scrollMid[2][2] = {};
    float m_scrollRange[2][2] = {};
    float m_colorMult = 1.0f;
    float m_alphaMult = 1.0f;
    std::vector<float> m_cutoffTimes;
    std::vector<float> m_cutoffValues;
};

// Texture transform index of each ribbon texture layer, resolved at load because skin setup can rebuild the combo table.
struct ModernRibbon {
    uint16_t m_layerTransforms[3] = { 0xFFFF, 0xFFFF, 0xFFFF };
};

// True when the loaded model bytes are an MD21 container.
bool IsModernContainer(const void* data, uint32_t size);

// Runs before M2Init: demuxes the container, slides the body to the buffer base, updates size and rewrites the records into the 3.3.5 shape. Null fails the load.
ModernModel* PrepareModel(M2Data* data, uint32_t& size, const char* fileName);

// Runs after M2Init: TXID texture names and the reference clamps.
void FinishModel(ModernModel* model, M2Data* data);

void Destroy(ModernModel* model);

// The modern extras for particle index, or null for a classic model.
const ModernParticle* GetParticle(const ModernModel* model, uint32_t index);

// The modern extras for ribbon index, or null for a classic model.
const ModernRibbon* GetRibbon(const ModernModel* model, uint32_t index);

// Rebuilds a modern skin profile into a new runtime layout skin (SIMD::AllocA16), or null on failure. May replace model header arrays.
M2SkinProfile* BuildSkin(ModernModel* model, M2Data* data, const M2SkinProfile* raw, uint32_t size, uint32_t maxBones);

// The model a particle emits (GPID) or spawns child emitters from (RPID), by FileDataID, or null.
const char* GeometryParticlePath(const ModernModel* model, uint32_t index);
const char* RecursiveParticlePath(const ModernModel* model, uint32_t index);

// The geoset id that gates particle index (PGD1), or 0 when the emitter is always on.
uint16_t ParticleGeoset(const ModernModel* model, uint32_t index);

// The three EDGF edge fade parameters of a modern batch, the retail defaults when its material has none.
void EdgeFadeParams(const ModernModel* model, const M2Batch* batch, float params[3]);

// The .phys FileDataID from the PFID chunk, or 0.
uint32_t PhysFileId(const ModernModel* model);

// The .phys bytes embedded in the PFDC chunk, or null.
const std::vector<uint8_t>* PhysData(const ModernModel* model);

// The skin file from the SFID chunk, or null.
const char* SkinFilePath(const ModernModel* model, uint32_t profile);

// The .anim file from the AFID chunk, or the name built from the source sequence id, or null.
const char* AnimFilePath(ModernModel* model, const char* modelFileName, uint32_t sequenceIndex, uint32_t id, uint32_t variation);

// Strips an AFM2 wrapper in place and returns the payload size, or returns size unchanged.
uint32_t UnwrapAnim(void* buffer, uint32_t size);

Module* GetModule();

}

#endif
