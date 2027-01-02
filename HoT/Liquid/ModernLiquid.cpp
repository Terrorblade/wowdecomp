#include "HoT/Liquid/ModernLiquid.h"
#include <cstring>
#include <unordered_map>
#include "Engine/Source/BlizzardCore/SFile2-Core.h"
#include "Engine/Source/Storm/H/storm.h"
#include "HoT/Core/Log.h"
#include "HoT/Models/Db2.h"

namespace HoT::Liquid {

// Every field of the 12.x tables is bit packed, so Db2Table widens each element to 4 bytes.
struct LiquidTypeRow {
    uint32_t m_id;
    int32_t m_name;
    int32_t m_textures[6];
    int32_t m_flags;
    int32_t m_soundBank;
    int32_t m_soundId;
    int32_t m_spellId;
    float m_darken[4];
    int32_t m_lightId;
    float m_particleScale;
    int32_t m_particleMovement;
    int32_t m_particleTexSlots;
    int32_t m_materialId;
    int32_t m_minimapStaticColor;
    int32_t m_frameCounts[6];
    uint32_t m_colors[3];
    float m_floats[38];
    int32_t m_ints[4];
    float m_coefficients[4];
};

static_assert(sizeof(LiquidTypeRow) == 308, "LiquidType.db2 row layout");

struct LiquidMaterialRow {
    uint32_t m_id;
    int32_t m_flags;
    int32_t m_lvf;
};

static const uint32_t s_typeStringColumns[2] = { 0, 1 };

// Retail magma reads this volume from xtextures/fx/noise.blob, shipped here as a 128x2048 BLP of its 16 slices.
static const char* s_magmaNoiseTexture = "XTextures\\fx\\magmanoise.blp";

enum MagmaTextureSlot : uint32_t {
    MAGMA_TEX_NOISE = 4,
};

static bool IsRenderedMaterial(uint32_t materialId) {
    return materialId == MODERN_MATERIAL_FEL || materialId == MODERN_MATERIAL_MAGMA || materialId == MODERN_MATERIAL_FOG || materialId == MODERN_MATERIAL_WATER || materialId == MODERN_MATERIAL_LEYLINE;
}

static bool TextureExists(const char* name) {
    if (!name || !*name) {
        return false;
    }

    char path[260];
    SStrPrintf(path, sizeof(path), name, 1);

    return SFile::FileExists(path) != 0;
}

// A row whose layers, normal frames or noise volume did not ship keeps its classic material rather than drawing nothing.
static bool HasRequiredTextures(const ModernLiquidType& type) {
    if (type.m_materialId == MODERN_MATERIAL_MAGMA) {
        return TextureExists(type.m_textures[1]) && TextureExists(type.m_textures[2]) && TextureExists(type.m_textures[3]) && TextureExists(type.m_textures[MAGMA_TEX_NOISE]);
    }

    if (type.m_materialId == MODERN_MATERIAL_FOG) {
        return TextureExists(type.m_textures[0]);
    }

    // Water reads only its bump and foam textures, and a tinted liquid such as Orange Slime keeps the classic look its own frames give it.
    if (type.m_materialId == MODERN_MATERIAL_WATER) {
        bool waterFrames = SStrStrI(type.m_textures[0], "\\river\\") || SStrStrI(type.m_textures[0], "\\ocean\\");
        return waterFrames && TextureExists(type.m_textures[2]) && TextureExists(type.m_textures[3]);
    }

    // Ley lines read their two detail layers and the bump, the third layer only feeds retail's displacement maps.
    if (type.m_materialId == MODERN_MATERIAL_LEYLINE) {
        return TextureExists(type.m_textures[0]) && TextureExists(type.m_textures[1]) && TextureExists(type.m_textures[3]);
    }

    return TextureExists(type.m_textures[0]) && TextureExists(type.m_textures[1]) && TextureExists(type.m_textures[5]);
}

static std::unordered_map<uint32_t, ModernLiquidType>& Types() {
    static std::unordered_map<uint32_t, ModernLiquidType>* s_types = nullptr;

    if (s_types) {
        return *s_types;
    }

    s_types = new std::unordered_map<uint32_t, ModernLiquidType>();

    // Leaked with the map, the texture names point into its string block.
    Models::Db2Table* typeTable = new Models::Db2Table(sizeof(LiquidTypeRow));
    Models::Db2Table materialTable(sizeof(LiquidMaterialRow));
    typeTable->SetStringColumns(s_typeStringColumns, 2);

    if (!typeTable->Load("LiquidType.db2") || !materialTable.Load("LiquidMaterial.db2")) {
        LOG_WARN << "liquid: LiquidType.db2 or LiquidMaterial.db2 unavailable, modern liquids use the classic materials";
        return *s_types;
    }

    for (uint32_t i = 0; i < typeTable->RowCount(); i++) {
        const LiquidTypeRow* row = static_cast<const LiquidTypeRow*>(typeTable->RowByIndex(i));

        // MaterialID and FrameCountTexture are uint8 in the retail schema, their pallet entries carry junk in the upper bits.
        if (!row || !IsRenderedMaterial(static_cast<uint32_t>(row->m_materialId) & 0xFF)) {
            continue;
        }

        const LiquidMaterialRow* material = static_cast<const LiquidMaterialRow*>(materialTable.RowById(row->m_materialId & 0xFF));
        ModernLiquidType& type = (*s_types)[row->m_id];

        for (uint32_t t = 0; t < 6; t++) {
            type.m_textures[t] = typeTable->Str(static_cast<uint32_t>(row->m_textures[t]));
            type.m_frameCounts[t] = static_cast<uint32_t>(row->m_frameCounts[t]) & 0xFF;
        }

        type.m_materialId = static_cast<uint32_t>(row->m_materialId) & 0xFF;

        // Retail magma samples only its three layers and the noise volume, slot 0's classic lava frames are never read.
        if (type.m_materialId == MODERN_MATERIAL_MAGMA) {
            type.m_textures[0] = "";
            type.m_textures[MAGMA_TEX_NOISE] = s_magmaNoiseTexture;
            type.m_frameCounts[MAGMA_TEX_NOISE] = 1;
        }

        // Retail fog reads only the density texture, the rest name render targets such as proceduralRiverDepthTex.
        if (type.m_materialId == MODERN_MATERIAL_FOG) {
            for (uint32_t t = 1; t < 6; t++) {
                type.m_textures[t] = "";
            }
        }
        type.m_colors[0] = row->m_colors[0];
        type.m_colors[1] = row->m_colors[1];
        memcpy(type.m_floats, row->m_floats, sizeof(type.m_floats));
        memcpy(type.m_ints, row->m_ints, sizeof(type.m_ints));
        memcpy(type.m_coefficients, row->m_coefficients, sizeof(type.m_coefficients));
        // Fel blends its shore and writes no depth like retail, so it needs the transparent pass after the opaque doodads that sit in it.
        // Magma stays opaque but draws there too, after the scene depth copy its terrain clip reads, and water after the scene color copy it refracts.
        type.m_transparent = (material && (material->m_flags & 1)) || type.m_materialId == MODERN_MATERIAL_MAGMA || ReadsSceneColor(type.m_materialId);

        if (!HasRequiredTextures(type)) {
            s_types->erase(row->m_id);
        }
    }

    LOG_INFO << "liquid: " << s_types->size() << " retail liquid types render natively";

    return *s_types;
}

bool ReadsSceneColor(uint32_t materialId) {
    return materialId == MODERN_MATERIAL_WATER || materialId == MODERN_MATERIAL_OCEAN || materialId == MODERN_MATERIAL_LEYLINE;
}

const ModernLiquidType* FindType(uint32_t liquidType) {
    std::unordered_map<uint32_t, ModernLiquidType>& types = Types();
    auto it = types.find(liquidType);

    return it != types.end() ? &it->second : nullptr;
}

}
