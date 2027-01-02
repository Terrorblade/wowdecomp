#include "Liquid.h"
#include "Engine/Source/Gx/CGxDevice/CGxDevice.h"
#include "Engine/Source/Services/SysMessage.h"
#include "WoW/Source/DB/WowClientDB.h"
#include "WoW/Source/DB/Rec/LiquidTypeRec.h"
#include "WoW/Source/DB/Rec/LiquidMaterialRec.h"
#include "HoT/Liquid/ModernLiquid.h"

// STATIC: 0x00D43B24
TSGrowableArray<Liquid::IMaterial*> Liquid::CMaterialBank::s_materials;

// VERIFY: 8e2d4258 manual
// OFFSET: 0x008A1F50
void Liquid::CMaterialBank::Destroy() {
    for (uint32_t i = 0; i < Liquid::CMaterialBank::s_materials.Count(); i++) {
        if (Liquid::CMaterialBank::s_materials[i]) {
            Liquid::CMaterialBank::s_materials[i]->Release();
        }
    }

    Liquid::CMaterialBank::s_materials.SetCount(0);
}

// VERIFY: 5f91fa25 auto
// OFFSET: 0x008A4280
void Liquid::ClearMaterials() {
    Liquid::s_procWaterAllocator.Clear(".?AVCMaterialProcWater@Liquid@@", SLOG_OBJECT, 1);
    Liquid::s_procWaterFFPAllocator.Clear(".?AVCMaterialProcWaterFFP@Liquid@@", SLOG_OBJECT, 1);
    Liquid::s_waterAllocator.Clear(".?AVCMaterialWater@Liquid@@", SLOG_OBJECT, 1);
    Liquid::s_waterNoSpecAllocator.Clear(".?AVCMaterialWaterNoSpec@Liquid@@", SLOG_OBJECT, 1);
    Liquid::s_waterFFPAllocator.Clear(".?AVCMaterialWaterFFP@Liquid@@", SLOG_OBJECT, 1);
    Liquid::s_magmaAllocator.Clear(".?AVCMaterialMagma@Liquid@@", SLOG_OBJECT, 1);
    Liquid::s_magmaFFPAllocator.Clear(".?AVCMaterialMagmaFFP@Liquid@@", SLOG_OBJECT, 1);
    Liquid::s_felAllocator.Clear(".?AVCMaterialFel@Liquid@@", SLOG_OBJECT, 1);
    Liquid::s_magmaRetailAllocator.Clear(".?AVCMaterialMagmaRetail@Liquid@@", SLOG_OBJECT, 1);
    Liquid::s_fogRetailAllocator.Clear(".?AVCMaterialFogRetail@Liquid@@", SLOG_OBJECT, 1);
}

// HoT: retail materials run on the built in vs_3_0 and ps_3_0 bytecode. Direct3D 9 (dxvk on Linux) runs it as is and
// Metal translates it. The OpenGL device only has ARB programs, so it keeps the classic material like the FFP path.
const HoT::Liquid::ModernLiquidType* Liquid::GetModernType(uint32_t liquidType) {
    if (!Liquid::s_shadersEnabled || !g_theGxDevicePtr) {
        return nullptr;
    }

    EGxApi api = g_theGxDevicePtr->DeviceApi();

    if (api != GxApi_D3d9 && api != GxApi_D3d9Ex && api != GxApi_Metal) {
        return nullptr;
    }

    const CGxCaps& caps = g_theGxDevicePtr->Caps();

    if (caps.m_shaderTargets[GxSh_Vertex] < GxShVS_vs_3_0 || caps.m_shaderTargets[GxSh_Pixel] < GxShPS_ps_3_0) {
        return nullptr;
    }

    return HoT::Liquid::FindType(liquidType);
}

// VERIFY: 85245160 auto
// OFFSET: 0x008A1FA0
Liquid::IMaterial* Liquid::CMaterialBank::GetMaterial(uint32_t liquidType) {
    LiquidTypeRec* typeRec;

    while (true) {
        if (!Liquid::s_materialBankRefCount) {
            return nullptr;
        }

        typeRec = Liquid::s_liquidTypeDB->GetRecord(liquidType);

        if (typeRec) {
            break;
        }

        if (liquidType == 1) {
            return nullptr;
        }

        SysMsgPrintf(SYSMSG_ERROR, SYSMSG_FILTER_WORLD, "Material Bank: Liquid type [%d] not found, defaulting to water!", liquidType);
        liquidType = LIQUID_TYPE_WATER;
    }

    uint32_t materialId = typeRec->m_materialID;
    const HoT::Liquid::ModernLiquidType* modern = Liquid::GetModernType(liquidType);

    // HoT: retail material ids overlap the classic ones (magma is 2 in both), so retail materials get their own bank slots.
    if (modern) {
        materialId = HoT::Liquid::MODERN_MATERIAL_SLOT_BASE + modern->m_materialId;
    } else if (materialId < 1 || materialId > 3) {
        materialId = 1;
    }

    if (materialId < Liquid::CMaterialBank::s_materials.Count() && Liquid::CMaterialBank::s_materials.m_data[materialId]) {
        return Liquid::CMaterialBank::s_materials.m_data[materialId];
    }

    bool vertexShaders = g_theGxDevicePtr->Caps().m_shaderTargets[GxSh_Vertex] >= GxShVS_vs_1_1;
    bool shaders = Liquid::s_shadersEnabled && vertexShaders && g_theGxDevicePtr->Caps().m_shaderTargets[GxSh_Pixel] >= GxShPS_ps_2_0;

    Liquid::IMaterial* material = nullptr;

    switch (materialId) {
        case LIQUID_MATERIAL_WATER:
            if (shaders) {
                if (Liquid::s_specularEnabled) {
                    material = Liquid::CMaterialWater::Create();
                } else {
                    material = Liquid::CMaterialWaterNoSpec::Create();
                }
            } else {
                material = Liquid::CMaterialWaterFFP::Create();
            }
            break;

        case LIQUID_MATERIAL_MAGMA:
            if (shaders) {
                material = Liquid::CMaterialMagma::Create();
            } else {
                material = Liquid::CMaterialMagmaFFP::Create();
            }
            break;

        case LIQUID_MATERIAL_PROCEDURAL_WATER:
            if (shaders) {
                material = Liquid::CMaterialProcWater::Create();
            } else {
                material = Liquid::CMaterialProcWaterFFP::Create();
            }
            break;

        case HoT::Liquid::MODERN_MATERIAL_SLOT_BASE + HoT::Liquid::MODERN_MATERIAL_FEL:
            material = Liquid::CMaterialFel::Create();
            break;

        case HoT::Liquid::MODERN_MATERIAL_SLOT_BASE + HoT::Liquid::MODERN_MATERIAL_MAGMA:
            material = Liquid::CMaterialMagmaRetail::Create();
            break;

        case HoT::Liquid::MODERN_MATERIAL_SLOT_BASE + HoT::Liquid::MODERN_MATERIAL_FOG:
            material = Liquid::CMaterialFogRetail::Create();
            break;

        case HoT::Liquid::MODERN_MATERIAL_SLOT_BASE + HoT::Liquid::MODERN_MATERIAL_WATER:
            material = Liquid::CMaterialWaterRetail::Create();
            break;

        case HoT::Liquid::MODERN_MATERIAL_SLOT_BASE + HoT::Liquid::MODERN_MATERIAL_LEYLINE:
            material = Liquid::CMaterialLeyLineRetail::Create();
            break;
    }

    Liquid::CMaterialBank::s_materials.GrowToFit(materialId, 1);
    Liquid::CMaterialBank::s_materials.m_data[materialId] = material;

    return material;
}
