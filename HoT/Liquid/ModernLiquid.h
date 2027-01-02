#ifndef HOT_LIQUID_MODERNLIQUID_H
#define HOT_LIQUID_MODERNLIQUID_H

#include <cstdint>

// Retail liquid settings from LiquidType.db2 and LiquidMaterial.db2, for the liquid types whose material renders natively here.
namespace HoT::Liquid {

enum ModernMaterial : uint32_t {
    MODERN_MATERIAL_WATER = 1,
    MODERN_MATERIAL_MAGMA = 2,
    MODERN_MATERIAL_OCEAN = 3,
    MODERN_MATERIAL_FOG = 10,
    MODERN_MATERIAL_LEYLINE = 12,
    MODERN_MATERIAL_FEL = 13,
    // Liquid::CMaterialBank slot of a retail material is this plus its id, clear of the classic 1 to 3.
    MODERN_MATERIAL_SLOT_BASE = 32,
};

struct ModernLiquidType {
    const char* m_textures[6];
    uint32_t m_materialId;
    uint32_t m_frameCounts[6];
    uint32_t m_colors[2];
    float m_floats[18];
    int32_t m_ints[4];
    float m_coefficients[4];
    bool m_transparent;
};

// The retail row for liquidType when its material has a renderer here, otherwise nullptr.
const ModernLiquidType* FindType(uint32_t liquidType);

// True for the retail materials that refract the scene color behind them.
bool ReadsSceneColor(uint32_t materialId);

}

#endif
