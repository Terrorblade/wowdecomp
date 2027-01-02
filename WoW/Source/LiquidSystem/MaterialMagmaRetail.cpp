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
static const uint32_t NOISE_CYCLE_MS = 600000;
static const uint32_t NOISE_SLICES = 16;

// Depth buffer steps either side of the terrain where the lava gives way, plus a floor in yards for the depth bias of the terrain draw.
static const float TERRAIN_FIGHT_STEPS = 4.0f;
static const float TERRAIN_FIGHT_MIN = 0.002f;
static const float DEPTH_STEPS = 16777216.0f;

enum MagmaTextureSlot : uint32_t {
    MAGMA_TEX_LAYER0 = 1,
    MAGMA_TEX_LAYER1 = 2,
    MAGMA_TEX_LAYER2 = 3,
    MAGMA_TEX_NOISE = 4,
};

enum MagmaUvTransform : uint32_t {
    MAGMA_UV_SINE = 0,
    MAGMA_UV_NOISE_A = 1,
    MAGMA_UV_NOISE_B = 2,
    MAGMA_UV_LAYER0 = 3,
    MAGMA_UV_COUNT = 6,
};

struct MagmaVSConstants {
    C44Matrix m_modelViewProj;
    C44Matrix m_worldFromCamera;
    C4Vector m_uvTransforms[MAGMA_UV_COUNT * 2];
};

struct MagmaPSConstants {
    C4Vector m_baseColor;
    C4Vector m_noiseSlices;
    C4Vector m_fogColor;
    C4Vector m_fog;
    C4Vector m_terrainView;
    C4Vector m_terrainBand;
    C4Vector m_scene;
};

CDataAllocator Liquid::s_magmaRetailAllocator(sizeof(Liquid::CMaterialMagmaRetail), 8);

int32_t Liquid::CMaterialMagmaRetail::s_refCount;

CGxShader* Liquid::CMaterialMagmaRetail::s_vertexShader;

CGxShader* Liquid::CMaterialMagmaRetail::s_pixelShader;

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

Liquid::CMaterialMagmaRetail::CMaterialMagmaRetail() {
    if (Liquid::CMaterialMagmaRetail::s_refCount++ == 0) {
        Liquid::CMaterialMagmaRetail::s_vertexShader = Liquid::CreateBuiltInShader(GxSh_Vertex, "HoT_LiquidMagma", LiquidShaderCode::s_magmaVertex, sizeof(LiquidShaderCode::s_magmaVertex));
        Liquid::CMaterialMagmaRetail::s_pixelShader = Liquid::CreateBuiltInShader(GxSh_Pixel, "HoT_LiquidMagma", LiquidShaderCode::s_magmaPixel, sizeof(LiquidShaderCode::s_magmaPixel));
    }
}

Liquid::CMaterialMagmaRetail::~CMaterialMagmaRetail() {
    if (Liquid::CMaterialMagmaRetail::s_refCount-- == 1) {
        if (Liquid::CMaterialMagmaRetail::s_vertexShader) {
            g_theGxDevicePtr->ShaderDestroy(Liquid::CMaterialMagmaRetail::s_vertexShader);
            Liquid::CMaterialMagmaRetail::s_vertexShader = nullptr;
        }

        if (Liquid::CMaterialMagmaRetail::s_pixelShader) {
            g_theGxDevicePtr->ShaderDestroy(Liquid::CMaterialMagmaRetail::s_pixelShader);
            Liquid::CMaterialMagmaRetail::s_pixelShader = nullptr;
        }
    }
}

void Liquid::CMaterialMagmaRetail::Release() {
    this->~CMaterialMagmaRetail();
    Liquid::s_magmaRetailAllocator.PutData(this, nullptr, 0);
}

Liquid::CMaterialMagmaRetail* Liquid::CMaterialMagmaRetail::Create() {
    void* mem = Liquid::s_magmaRetailAllocator.GetData(0, ".?AVCMaterialMagmaRetail@Liquid@@", SLOG_OBJECT);
    return mem ? new (mem) Liquid::CMaterialMagmaRetail() : nullptr;
}

void Liquid::CMaterialMagmaRetail::Render(Liquid::IEnvironment* environment, Liquid::IGeomFactory* geomFactory, Liquid::IWaveManager* waveManager, const C3Vector& cameraPos, const C44Matrix* transform, const CAaSphere* bounds, Liquid::CMaterialSettings* settings) {
    CGxTex* layer0 = settings->GetTexture(MAGMA_TEX_LAYER0, 0);
    CGxTex* layer1 = settings->GetTexture(MAGMA_TEX_LAYER1, 0);
    CGxTex* layer2 = settings->GetTexture(MAGMA_TEX_LAYER2, 0);
    CGxTex* noise = settings->GetTexture(MAGMA_TEX_NOISE, 0);

    if (!layer0 || !layer1 || !layer2 || !noise || !Liquid::CMaterialMagmaRetail::s_vertexShader || !Liquid::CMaterialMagmaRetail::s_pixelShader) {
        return;
    }

    g_theGxDevicePtr->RsPush();
    g_theGxDevicePtr->RsSet(GxRs_Culling, 0);
    g_theGxDevicePtr->RsSet(GxRs_Fog, 0);
    g_theGxDevicePtr->RsSet(GxRs_BlendingMode, GxBlend_Opaque);

    C44Matrix identity;
    const C44Matrix& world = geomFactory->SetTransform(const_cast<C44Matrix*>(transform)) ? identity : *transform;
    Liquid::SetShaderTransforms(cameraPos, world);

    // Only for the fog constants, magma is unlit.
    CM2Lighting lighting(*bounds);
    environment->SelectLights(&lighting);
    Liquid::SetShaderLighting(lighting);

    MagmaVSConstants vs;
    vs.m_modelViewProj = Liquid::s_psConstants.m_modelViewProj;
    vs.m_worldFromCamera = world;
    vs.m_worldFromCamera.d0 -= cameraPos.x;
    vs.m_worldFromCamera.d1 -= cameraPos.y;
    vs.m_worldFromCamera.d2 -= cameraPos.z;

    // Retail adds the LiquidObject flow to the scroll, the loaders do not keep that id, so the flow is zero like 2217's lava.
    uint32_t timeMs = OsGetAsyncTimeMs();
    float flowSpeed = 0.0f;
    float flowDegrees = 0.0f;
    float scrollU = (settings->GetFloat(0) + flowSpeed) * cosf(flowDegrees * DEG_TO_RAD);
    float scrollV = (settings->GetFloat(1) + flowSpeed) * sinf(flowDegrees * DEG_TO_RAD);
    float offsetU = ScrollFraction(timeMs, scrollU);
    float offsetV = ScrollFraction(timeMs, scrollV);
    float noiseOffsetU = ScrollFraction(timeMs, scrollU * 0.5f);
    float noiseOffsetV = ScrollFraction(timeMs, scrollV * 0.5f);
    float noiseScale = settings->GetFloat(2);
    float noiseDegrees = settings->GetFloat(3);

    SetUvTransform(vs.m_uvTransforms, MAGMA_UV_SINE, 0.0f, 1.0f, offsetU, offsetV);
    SetUvTransform(vs.m_uvTransforms, MAGMA_UV_NOISE_A, noiseDegrees, noiseScale * 0.617f, noiseOffsetU, noiseOffsetV);
    SetUvTransform(vs.m_uvTransforms, MAGMA_UV_NOISE_B, noiseDegrees, noiseScale * 0.474f, noiseOffsetU, noiseOffsetV);

    for (uint32_t i = 0; i < 3; i++) {
        SetUvTransform(vs.m_uvTransforms, MAGMA_UV_LAYER0 + i, settings->GetFloat(7 + i), settings->GetFloat(4 + i), offsetU, offsetV);
    }

    // Int[2] is the base color as 0xRRGGBB, some rows carry a 0x01000000 bias.
    uint32_t color = static_cast<uint32_t>(settings->GetInt(2));

    if (color >= 0x01000000) {
        color -= 0x01000000;
    }

    float cycle = static_cast<float>(timeMs % NOISE_CYCLE_MS) / static_cast<float>(NOISE_CYCLE_MS) * static_cast<float>(NOISE_SLICES);
    uint32_t slice = static_cast<uint32_t>(cycle) % NOISE_SLICES;

    MagmaPSConstants ps;
    ps.m_baseColor = Vec4(((color >> 16) & 0xFF) / 255.0f, ((color >> 8) & 0xFF) / 255.0f, (color & 0xFF) / 255.0f, 1.0f);
    ps.m_noiseSlices = Vec4(slice / static_cast<float>(NOISE_SLICES), ((slice + 1) % NOISE_SLICES) / static_cast<float>(NOISE_SLICES), cycle - floorf(cycle), 0.0f);
    ps.m_fogColor = Liquid::s_psConstants.m_fogColor;
    ps.m_fog = Liquid::s_vsConstants.m_fog;

    // HoT: one depth step spans viewDepth^2 / (|d2| * 2^24) yards, the projection's d2 is about the near plane.
    C44Matrix view;
    GxXformView(view);
    C3Vector forward(view.a2, view.b2, view.c2);
    float forwardLength = sqrtf(forward.x * forward.x + forward.y * forward.y + forward.z * forward.z);
    float nearTerm = fabsf(g_theGxDevicePtr->m_projNative.d2);
    CGxTex* sceneDepth = Liquid::SceneDepth();
    bool clipFight = (sceneDepth || geomFactory->HasTerrainDepth()) && forwardLength > 0.0f && nearTerm > 0.0f;
    forward = forwardLength > 0.0f ? forward * (1.0f / forwardLength) : C3Vector(0.0f, 0.0f, 1.0f);
    ps.m_terrainView = Vec4(forward.x, forward.y, forward.z, clipFight ? 1.0f : 0.0f);
    ps.m_terrainBand = Vec4(clipFight ? TERRAIN_FIGHT_STEPS / (nearTerm * DEPTH_STEPS) : 0.0f, TERRAIN_FIGHT_MIN, sceneDepth ? 1.0f : 0.0f, 0.0f);
    ps.m_scene = Liquid::SceneConstants();

    g_theGxDevicePtr->RsSet(GxRs_Texture0, layer0);
    g_theGxDevicePtr->RsSet(GxRs_Texture1, layer1);
    g_theGxDevicePtr->RsSet(GxRs_Texture2, layer2);
    g_theGxDevicePtr->RsSet(GxRs_Texture3, noise);
    g_theGxDevicePtr->RsSet(GxRs_Texture7, sceneDepth);

    g_theGxDevicePtr->ShaderConstantsSet(GxSh_Vertex, 0, reinterpret_cast<const float*>(&vs), sizeof(vs) / sizeof(C4Vector));
    g_theGxDevicePtr->ShaderConstantsSet(GxSh_Pixel, 0, reinterpret_cast<const float*>(&ps), sizeof(ps) / sizeof(C4Vector));
    g_theGxDevicePtr->RsSet(GxRs_VertexShader, Liquid::CMaterialMagmaRetail::s_vertexShader);
    g_theGxDevicePtr->RsSet(GxRs_PixelShader, Liquid::CMaterialMagmaRetail::s_pixelShader);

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
