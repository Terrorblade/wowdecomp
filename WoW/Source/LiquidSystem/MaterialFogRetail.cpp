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

static const float DEG_TO_RAD = 0.017453292f;

enum FogTextureSlot : uint32_t {
    FOG_TEX_DENSITY = 0,
};

struct FogVSConstants {
    C44Matrix m_modelViewProj;
    C44Matrix m_worldFromCamera;
    C4Vector m_uvTransforms[4];
};

struct FogPSConstants {
    C4Vector m_color;
    C4Vector m_params;
    C4Vector m_fogColor;
    C4Vector m_fog;
    C4Vector m_scene;
    C4Vector m_volume;
};

CDataAllocator Liquid::s_fogRetailAllocator(sizeof(Liquid::CMaterialFogRetail), 8);

int32_t Liquid::CMaterialFogRetail::s_refCount;

CGxShader* Liquid::CMaterialFogRetail::s_vertexShader;

CGxShader* Liquid::CMaterialFogRetail::s_pixelShader;

static C4Vector Vec4(float x, float y, float z, float w) {
    C4Vector v;
    v.x = x;
    v.y = y;
    v.z = z;
    v.w = w;
    return v;
}

// Retail's texture scroll: the fraction of the period 1000 / speed milliseconds, running backwards for a negative speed.
static float ScrollFraction(uint32_t timeMs, float speed) {
    if (speed > 0.00000001f && speed < 1000.0f) {
        uint32_t period = static_cast<uint32_t>(1000.0f / speed);
        return period ? static_cast<float>(timeMs % period) / static_cast<float>(period) : 0.0f;
    }

    if (speed < -0.00000001f && speed > -1000.0f) {
        uint32_t period = static_cast<uint32_t>(-1000.0f / speed);
        return period ? 1.0f - static_cast<float>(timeMs % period) / static_cast<float>(period) : 0.0f;
    }

    return 0.0f;
}

// Rotate by degrees and scale, then translate, as two rows of a 2x3 transform.
static void SetUvTransform(C4Vector* rows, uint32_t index, float degrees, float scale, float offsetU, float offsetV) {
    float c = cosf(degrees * DEG_TO_RAD) * scale;
    float s = sinf(degrees * DEG_TO_RAD) * scale;
    rows[index * 2] = Vec4(c, -s, offsetU, 0.0f);
    rows[index * 2 + 1] = Vec4(s, c, offsetV, 0.0f);
}

Liquid::CMaterialFogRetail::CMaterialFogRetail() {
    if (Liquid::CMaterialFogRetail::s_refCount++ == 0) {
        Liquid::CMaterialFogRetail::s_vertexShader = Liquid::CreateBuiltInShader(GxSh_Vertex, "HoT_LiquidFog", LiquidShaderCode::s_fogVertex, sizeof(LiquidShaderCode::s_fogVertex));
        Liquid::CMaterialFogRetail::s_pixelShader = Liquid::CreateBuiltInShader(GxSh_Pixel, "HoT_LiquidFog", LiquidShaderCode::s_fogPixel, sizeof(LiquidShaderCode::s_fogPixel));
    }
}

Liquid::CMaterialFogRetail::~CMaterialFogRetail() {
    if (Liquid::CMaterialFogRetail::s_refCount-- == 1) {
        if (Liquid::CMaterialFogRetail::s_vertexShader) {
            g_theGxDevicePtr->ShaderDestroy(Liquid::CMaterialFogRetail::s_vertexShader);
            Liquid::CMaterialFogRetail::s_vertexShader = nullptr;
        }

        if (Liquid::CMaterialFogRetail::s_pixelShader) {
            g_theGxDevicePtr->ShaderDestroy(Liquid::CMaterialFogRetail::s_pixelShader);
            Liquid::CMaterialFogRetail::s_pixelShader = nullptr;
        }
    }
}

void Liquid::CMaterialFogRetail::Release() {
    this->~CMaterialFogRetail();
    Liquid::s_fogRetailAllocator.PutData(this, nullptr, 0);
}

Liquid::CMaterialFogRetail* Liquid::CMaterialFogRetail::Create() {
    void* mem = Liquid::s_fogRetailAllocator.GetData(0, ".?AVCMaterialFogRetail@Liquid@@", SLOG_OBJECT);
    return mem ? new (mem) Liquid::CMaterialFogRetail() : nullptr;
}

// Retail draws this material only in the transparent pass, alpha blended with depth test and no depth write.
void Liquid::CMaterialFogRetail::Render(Liquid::IEnvironment* environment, Liquid::IGeomFactory* geomFactory, Liquid::IWaveManager* waveManager, const C3Vector& cameraPos, const C44Matrix* transform, const CAaSphere* bounds, Liquid::CMaterialSettings* settings) {
    CGxTex* density = settings->GetTexture(FOG_TEX_DENSITY, 0);

    if (!density || !Liquid::CMaterialFogRetail::s_vertexShader || !Liquid::CMaterialFogRetail::s_pixelShader) {
        return;
    }

    g_theGxDevicePtr->RsPush();
    g_theGxDevicePtr->RsSet(GxRs_Culling, 0);
    g_theGxDevicePtr->RsSet(GxRs_Fog, 0);
    g_theGxDevicePtr->RsSet(GxRs_BlendingMode, GxBlend_Alpha);
    g_theGxDevicePtr->RsSet(GxRs_DepthWrite, 0);

    C44Matrix identity;
    const C44Matrix& world = geomFactory->SetTransform(const_cast<C44Matrix*>(transform)) ? identity : *transform;
    Liquid::SetShaderTransforms(cameraPos, world);

    // Only for the fog constants, the layer is unlit below the froxel fog retail has.
    CM2Lighting lighting(*bounds);
    environment->SelectLights(&lighting);
    Liquid::SetShaderLighting(lighting);

    FogVSConstants vs;
    vs.m_modelViewProj = Liquid::s_psConstants.m_modelViewProj;
    vs.m_worldFromCamera = world;
    vs.m_worldFromCamera.d0 -= cameraPos.x;
    vs.m_worldFromCamera.d1 -= cameraPos.y;
    vs.m_worldFromCamera.d2 -= cameraPos.z;

    // Floats 3 and 4 scale the two lookups, 5 turns both, 9 and 10 scroll them along u.
    uint32_t timeMs = OsGetAsyncTimeMs();
    float degrees = settings->GetFloat(5);
    SetUvTransform(vs.m_uvTransforms, 0, degrees, settings->GetFloat(3), ScrollFraction(timeMs, settings->GetFloat(9)), 0.0f);
    SetUvTransform(vs.m_uvTransforms, 1, degrees, settings->GetFloat(4), ScrollFraction(timeMs, settings->GetFloat(10)), 0.0f);

    const CImVector& color = settings->m_colors[0];

    FogPSConstants ps;
    ps.m_color = Vec4(color.r / 255.0f, color.g / 255.0f, color.b / 255.0f, color.a / 255.0f);
    ps.m_params = Vec4(settings->GetFloat(1), settings->GetFloat(0), 0.0f, 0.0f);
    ps.m_fogColor = Liquid::s_psConstants.m_fogColor;
    ps.m_fog = Liquid::s_vsConstants.m_fog;

    // Retail's high quality fog is a volume over the scene depth, Float[0] thins it with the camera height and Float[1] sets the density.
    CGxTex* sceneDepth = Liquid::SceneDepth();
    ps.m_scene = Liquid::SceneConstants();
    ps.m_volume = Vec4(sceneDepth ? 1.0f : 0.0f, expf(-cameraPos.z * settings->GetFloat(0)), settings->GetFloat(1), 0.0f);

    g_theGxDevicePtr->RsSet(GxRs_Texture0, density);
    g_theGxDevicePtr->RsSet(GxRs_Texture1, sceneDepth);

    g_theGxDevicePtr->ShaderConstantsSet(GxSh_Vertex, 0, reinterpret_cast<const float*>(&vs), sizeof(vs) / sizeof(C4Vector));
    g_theGxDevicePtr->ShaderConstantsSet(GxSh_Pixel, 0, reinterpret_cast<const float*>(&ps), sizeof(ps) / sizeof(C4Vector));
    g_theGxDevicePtr->RsSet(GxRs_VertexShader, Liquid::CMaterialFogRetail::s_vertexShader);
    g_theGxDevicePtr->RsSet(GxRs_PixelShader, Liquid::CMaterialFogRetail::s_pixelShader);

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
