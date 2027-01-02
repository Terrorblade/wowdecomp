#include "Liquid.h"
#include <cmath>
#include <cstdint>
#include "Engine/Source/Gx/CGxDevice/CGxDevice.h"
#include "Engine/Source/Gx/CGxDevice/CGxShader.h"
#include "Engine/Source/Gx/Gx.h"
#include "Engine/Source/Model2/M2Light.h"
#include "Engine/Source/Os/TimeManager.h"
#include "Engine/Source/Storm/H/storm.h"
#include "WoW/Source/LiquidSystem/LiquidShaderCode.h"
#include "WoW/Source/WorldClient/DayNight__DNInfo.h"

static const float DEG_TO_RAD = 0.017453292f;
static const float WATER_SPEC_EXP = 50.0f;

// Retail adds this to the LiquidObject flow speed, the ADT loader does not keep that id so only the base drift is left.
static const float WATER_BASE_FLOW = 0.015f;

enum WaterTextureSlot : uint32_t {
    WATER_TEX_DEPTH = 1,
    WATER_TEX_NORMAL = 2,
    WATER_TEX_FOAM = 3,
};

struct WaterVSConstants {
    C44Matrix m_modelViewProj;
    C44Matrix m_worldFromCamera;
    C4Vector m_cameraPos;
    C4Vector m_rotationA;
    C4Vector m_rotationB;
    C4Vector m_flow;
    C4Vector m_depthCurve;
    C4Vector m_colorParams;
};

struct WaterPSConstants {
    C4Vector m_toSun;
    C4Vector m_ambient;
    C4Vector m_diffuse;
    C4Vector m_specular;
    C4Vector m_closeColor;
    C4Vector m_farColor;
    C4Vector m_skyColor;
    C4Vector m_surface;
    C4Vector m_flags;
    C4Vector m_fog;
    C4Vector m_fogColor;
    C4Vector m_scene;
    C44Matrix m_reflectViewProj;
};

CDataAllocator Liquid::s_waterRetailAllocator(sizeof(Liquid::CMaterialWaterRetail), 8);

int32_t Liquid::CMaterialWaterRetail::s_refCount;

CGxShader* Liquid::CMaterialWaterRetail::s_vertexShader;

CGxShader* Liquid::CMaterialWaterRetail::s_pixelShader;

static C4Vector Vec4(float x, float y, float z, float w) {
    C4Vector v;
    v.x = x;
    v.y = y;
    v.z = z;
    v.w = w;
    return v;
}

static C4Vector ColorVec4(const CImVector& color, float alpha) {
    return Vec4(color.r / 255.0f, color.g / 255.0f, color.b / 255.0f, alpha);
}

// Retail's RotZ then Scale, the two rows a uv is multiplied by.
static C4Vector Rotation(float degrees, float scale) {
    float c = cosf(degrees * DEG_TO_RAD) * scale;
    float s = sinf(degrees * DEG_TO_RAD) * scale;
    return Vec4(c, s, -s, c);
}

static float FlowFraction(uint32_t timeMs, float speed) {
    if (speed <= 0.00001f || speed >= 1000.0f) {
        return 0.0f;
    }

    uint32_t period = static_cast<uint32_t>(1000.0f / speed);
    return period ? static_cast<float>(timeMs % period) / static_cast<float>(period) : 0.0f;
}

Liquid::CMaterialWaterRetail::CMaterialWaterRetail() {
    if (Liquid::CMaterialWaterRetail::s_refCount++ == 0) {
        Liquid::CMaterialWaterRetail::s_vertexShader = Liquid::CreateBuiltInShader(GxSh_Vertex, "HoT_LiquidWater", LiquidShaderCode::s_waterVertex, sizeof(LiquidShaderCode::s_waterVertex));
        Liquid::CMaterialWaterRetail::s_pixelShader = Liquid::CreateBuiltInShader(GxSh_Pixel, "HoT_LiquidWater", LiquidShaderCode::s_waterPixel, sizeof(LiquidShaderCode::s_waterPixel));
    }
}

Liquid::CMaterialWaterRetail::~CMaterialWaterRetail() {
    if (Liquid::CMaterialWaterRetail::s_refCount-- == 1) {
        if (Liquid::CMaterialWaterRetail::s_vertexShader) {
            g_theGxDevicePtr->ShaderDestroy(Liquid::CMaterialWaterRetail::s_vertexShader);
            Liquid::CMaterialWaterRetail::s_vertexShader = nullptr;
        }

        if (Liquid::CMaterialWaterRetail::s_pixelShader) {
            g_theGxDevicePtr->ShaderDestroy(Liquid::CMaterialWaterRetail::s_pixelShader);
            Liquid::CMaterialWaterRetail::s_pixelShader = nullptr;
        }
    }
}

void Liquid::CMaterialWaterRetail::Release() {
    this->~CMaterialWaterRetail();
    Liquid::s_waterRetailAllocator.PutData(this, nullptr, 0);
}

Liquid::CMaterialWaterRetail* Liquid::CMaterialWaterRetail::Create() {
    void* mem = Liquid::s_waterRetailAllocator.GetData(0, ".?AVCMaterialWaterRetail@Liquid@@", SLOG_OBJECT);
    return mem ? new (mem) Liquid::CMaterialWaterRetail() : nullptr;
}

void Liquid::CMaterialWaterRetail::Render(Liquid::IEnvironment* environment, Liquid::IGeomFactory* geomFactory, Liquid::IWaveManager* waveManager, const C3Vector& cameraPos, const C44Matrix* transform, const CAaSphere* bounds, Liquid::CMaterialSettings* settings) {
    CGxTex* normals = settings->GetTexture(WATER_TEX_NORMAL, 0);
    CGxTex* foam = settings->GetTexture(WATER_TEX_FOAM, 0);

    if (!normals || !foam || !Liquid::CMaterialWaterRetail::s_vertexShader || !Liquid::CMaterialWaterRetail::s_pixelShader) {
        return;
    }

    g_theGxDevicePtr->RsPush();
    g_theGxDevicePtr->RsSet(GxRs_Culling, 0);
    g_theGxDevicePtr->RsSet(GxRs_Fog, 0);
    // HoT: retail water tests depth without writing it and alpha blends its soft shoreline over the scene it refracts.
    g_theGxDevicePtr->RsSet(GxRs_BlendingMode, GxBlend_Alpha);
    g_theGxDevicePtr->RsSet(GxRs_DepthWrite, 0);

    C44Matrix identity;
    const C44Matrix& world = geomFactory->SetTransform(const_cast<C44Matrix*>(transform)) ? identity : *transform;
    Liquid::SetShaderTransforms(cameraPos, world);

    CM2Lighting lighting(*bounds);
    environment->SelectLights(&lighting);
    Liquid::SetShaderLighting(lighting);

    uint32_t timeMs = OsGetAsyncTimeMs();

    WaterVSConstants vs;
    vs.m_modelViewProj = Liquid::s_psConstants.m_modelViewProj;
    vs.m_worldFromCamera = world;
    vs.m_worldFromCamera.d0 -= cameraPos.x;
    vs.m_worldFromCamera.d1 -= cameraPos.y;
    vs.m_worldFromCamera.d2 -= cameraPos.z;
    vs.m_cameraPos = Vec4(cameraPos.x, cameraPos.y, cameraPos.z, 0.0f);
    vs.m_rotationA = Rotation(settings->GetFloat(5), settings->GetFloat(3));
    vs.m_rotationB = Rotation(settings->GetFloat(5), settings->GetFloat(4));
    vs.m_flow = Vec4(FlowFraction(timeMs, WATER_BASE_FLOW), 0.0f, static_cast<float>(timeMs % 10000) * 0.00031415926f, settings->GetFloat(8) * 32.0f);
    vs.m_depthCurve = Vec4(settings->m_coefficients[0], settings->m_coefficients[1], settings->m_coefficients[2], settings->m_coefficients[3]);
    vs.m_colorParams = Vec4(settings->GetFloat(2), 0.0f, 0.0f, 0.0f);

    // Retail picks the day/night band by the depth texture the type names, a WMO interior takes the WMO material color from the vertices instead.
    DayNight::DNInfo* info = DayNight::GetInfo();
    const char* depthName = settings->m_textureNames[WATER_TEX_DEPTH];
    WaterPSConstants ps;

    if (SStrStrI(depthName, "Ocean")) {
        ps.m_closeColor = ColorVec4(info->m_bands.m_waterColors[0], info->m_bands.m_oceanShallowAlpha);
        ps.m_farColor = ColorVec4(info->m_bands.m_waterColors[1], info->m_bands.m_oceanDeepAlpha);
    } else if (SStrStrI(depthName, "River")) {
        ps.m_closeColor = ColorVec4(info->m_bands.m_waterColors[2], info->m_bands.m_waterShallowAlpha);
        ps.m_farColor = ColorVec4(info->m_bands.m_waterColors[3], info->m_bands.m_waterDeepAlpha);
    } else if (environment->IsInterior()) {
        ps.m_closeColor = Vec4(1.0f, 1.0f, 1.0f, info->m_bands.m_waterShallowAlpha);
        ps.m_farColor = Vec4(1.0f, 1.0f, 1.0f, info->m_bands.m_waterDeepAlpha);
    } else {
        ps.m_closeColor = ColorVec4(info->m_bands.m_waterColors[3], info->m_bands.m_waterShallowAlpha);
        ps.m_farColor = ColorVec4(info->m_bands.m_waterColors[3], info->m_bands.m_waterDeepAlpha);
    }

    ps.m_toSun = Vec4(-lighting.m_sunDir.x, -lighting.m_sunDir.y, -lighting.m_sunDir.z, WATER_SPEC_EXP);
    ps.m_ambient = Vec4(lighting.m_sunAmbient.x, lighting.m_sunAmbient.y, lighting.m_sunAmbient.z, 1.0f);
    ps.m_diffuse = Vec4(lighting.m_sunDiffuse.x, lighting.m_sunDiffuse.y, lighting.m_sunDiffuse.z, 1.0f);
    ps.m_specular = Vec4(lighting.m_sunSpecular.x, lighting.m_sunSpecular.y, lighting.m_sunSpecular.z, 1.0f);
    ps.m_skyColor = Liquid::s_psConstants.m_fogColor;
    // Bump strengths, sun diffuse and specular scales, matched to the shader registers by what retail's values do.
    ps.m_surface = Vec4(settings->GetFloat(6), settings->GetFloat(14), settings->GetFloat(9), settings->GetFloat(10));
    ps.m_fog = Liquid::s_vsConstants.m_fog;
    ps.m_fogColor = Liquid::s_psConstants.m_fogColor;
    ps.m_scene = Liquid::SceneConstants();

    CGxTex* sceneColor = Liquid::SceneColor();
    CGxTex* sceneDepth = Liquid::SceneDepth();
    ps.m_flags = Vec4(settings->GetFloat(7) * 0.35f, sceneColor ? 1.0f : 0.0f, sceneDepth ? 1.0f : 0.0f, geomFactory->HasTerrainDepth() ? 1.0f : 0.0f);

    // The reflection ray is projected from camera relative world space, the view takes that space only when the liquid does.
    C44Matrix view;
    GxXformView(view);
    C44Matrix fromCamera;

    if (!Liquid::UseCameraRelativeCoords()) {
        fromCamera.d0 = cameraPos.x;
        fromCamera.d1 = cameraPos.y;
        fromCamera.d2 = cameraPos.z;
    }

    ps.m_reflectViewProj = fromCamera * view * g_theGxDevicePtr->m_projNative;

    g_theGxDevicePtr->RsSet(GxRs_Texture0, sceneColor);
    g_theGxDevicePtr->RsSet(GxRs_Texture1, sceneDepth);
    g_theGxDevicePtr->RsSet(GxRs_Texture2, normals);
    g_theGxDevicePtr->RsSet(GxRs_Texture3, foam);

    g_theGxDevicePtr->ShaderConstantsSet(GxSh_Vertex, 0, reinterpret_cast<const float*>(&vs), sizeof(vs) / sizeof(C4Vector));
    g_theGxDevicePtr->ShaderConstantsSet(GxSh_Pixel, 0, reinterpret_cast<const float*>(&ps), sizeof(ps) / sizeof(C4Vector));
    g_theGxDevicePtr->RsSet(GxRs_VertexShader, Liquid::CMaterialWaterRetail::s_vertexShader);
    g_theGxDevicePtr->RsSet(GxRs_PixelShader, Liquid::CMaterialWaterRetail::s_pixelShader);

    CGxBuf* vertexBuf = nullptr;
    CGxBuf* indexBuf = nullptr;
    CGxBatch batch;
    batch.m_primType = GxPrims_Last;
    batch.m_start = 0;
    batch.m_count = 0;
    batch.m_minIndex = 0;
    batch.m_maxIndex = 0;
    geomFactory->GetBuffers(GxVBF_PCT2, &vertexBuf, &indexBuf, &batch);
    GxPrimVertexPtr(vertexBuf, GxVBF_PCT2);
    g_theGxDevicePtr->PrimIndexPtr(indexBuf);
    g_theGxDevicePtr->Draw(&batch, 1);
    g_theGxDevicePtr->RsPop();
}
