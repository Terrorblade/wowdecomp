#include "Liquid.h"
#include <cmath>
#include <cstring>
#include "Engine/Source/Gx/CGxDevice/CGxDevice.h"
#include "Engine/Source/Gx/CGxDevice/CGxShader.h"
#include "Engine/Source/Gx/Gx.h"
#include "Engine/Source/Model2/M2Light.h"
#include "Engine/Source/Storm/H/storm.h"
#include "WoW/Source/LiquidSystem/LiquidShaderCode.h"

static const float FEL_SPEC_EXP = 6.0f;

// A surface this far under the terrain sits in a hole or a cave, where the floor is a WMO and the shore fade would hide it.
static const float FEL_SHORE_HIDDEN_GAP = -0.25f;

// The shore row is picked by hand, these keep it off the rows that wrap into the other edge of the texture.
static const float FEL_SHORE_MIN_V = 0.002f;
static const float FEL_SHORE_MAX_V = 0.99f;

enum FelTextureSlot : uint32_t {
    FEL_TEX_DEEP = 0,
    FEL_TEX_SHALLOW = 1,
    FEL_TEX_SPECULAR = 2,
    FEL_TEX_SHORE = 3,
    FEL_TEX_EMISSIVE = 4,
    FEL_TEX_NORMAL = 5,
};

struct FelVSConstants {
    C44Matrix m_modelViewProj;
    C44Matrix m_worldFromCamera;
    C4Vector m_uvTransforms[5];
    C4Vector m_depthCurve;
};

struct FelPSConstants {
    C4Vector m_toSun;
    C4Vector m_ambient;
    C4Vector m_diffuse;
    C4Vector m_specular;
    C4Vector m_fogColor;
    C4Vector m_params0;
    C4Vector m_params1;
    C4Vector m_sceneParams;
    C4Vector m_fog;
    C4Vector m_shoreView;
    C4Vector m_shoreParams;
    C4Vector m_scene;
};

CDataAllocator Liquid::s_felAllocator(sizeof(Liquid::CMaterialFel), 8);

int32_t Liquid::CMaterialFel::s_refCount;

CGxShader* Liquid::CMaterialFel::s_vertexShader;

CGxShader* Liquid::CMaterialFel::s_pixelShader;

// Gx rebuilds these from m_code after a device reset, the same as the MSDF text shaders.
CGxShader* Liquid::CreateBuiltInShader(EGxShTarget target, const char* name, const uint8_t* code, uint32_t size) {
    CGxShader* shader = g_theGxDevicePtr->m_shaderList[target].Ptr(name);

    if (!shader) {
        shader = g_theGxDevicePtr->m_shaderList[target].New(name, 0, 0);
        shader->m_target = target;
        shader->m_code.SetCount(size);
        memcpy(shader->m_code.m_data, code, size);
        shader->m_loaded = 0;
    }

    shader->m_refCount++;

    return shader;
}

static C4Vector Vec4(float x, float y, float z, float w) {
    C4Vector v;
    v.x = x;
    v.y = y;
    v.z = z;
    v.w = w;
    return v;
}

static C4Vector UvTransform(float scale, float offsetU, float offsetV) {
    return Vec4(scale, offsetU, offsetV, 0.0f);
}

Liquid::CMaterialFel::CMaterialFel() {
    if (Liquid::CMaterialFel::s_refCount++ == 0) {
        Liquid::CMaterialFel::s_vertexShader = Liquid::CreateBuiltInShader(GxSh_Vertex, "HoT_LiquidFel", LiquidShaderCode::s_felVertex, sizeof(LiquidShaderCode::s_felVertex));
        Liquid::CMaterialFel::s_pixelShader = Liquid::CreateBuiltInShader(GxSh_Pixel, "HoT_LiquidFel", LiquidShaderCode::s_felPixel, sizeof(LiquidShaderCode::s_felPixel));
    }
}

Liquid::CMaterialFel::~CMaterialFel() {
    if (Liquid::CMaterialFel::s_refCount-- == 1) {
        if (Liquid::CMaterialFel::s_vertexShader) {
            g_theGxDevicePtr->ShaderDestroy(Liquid::CMaterialFel::s_vertexShader);
            Liquid::CMaterialFel::s_vertexShader = nullptr;
        }

        if (Liquid::CMaterialFel::s_pixelShader) {
            g_theGxDevicePtr->ShaderDestroy(Liquid::CMaterialFel::s_pixelShader);
            Liquid::CMaterialFel::s_pixelShader = nullptr;
        }
    }
}

void Liquid::CMaterialFel::Release() {
    this->~CMaterialFel();
    Liquid::s_felAllocator.PutData(this, nullptr, 0);
}

Liquid::CMaterialFel* Liquid::CMaterialFel::Create() {
    void* mem = Liquid::s_felAllocator.GetData(0, ".?AVCMaterialFel@Liquid@@", SLOG_OBJECT);
    return mem ? new (mem) Liquid::CMaterialFel() : nullptr;
}

void Liquid::CMaterialFel::Render(Liquid::IEnvironment* environment, Liquid::IGeomFactory* geomFactory, Liquid::IWaveManager* waveManager, const C3Vector& cameraPos, const C44Matrix* transform, const CAaSphere* bounds, Liquid::CMaterialSettings* settings) {
    float frameSeconds = settings->GetFloat(12);
    uint32_t framePeriod = frameSeconds > 0.0f ? static_cast<uint32_t>(frameSeconds * 1000.0f) : 1;
    CGxTex* normalNext = nullptr;
    float frameBlend = 0.0f;
    CGxTex* normal = settings->GetTextureFrames(FEL_TEX_NORMAL, framePeriod, &normalNext, &frameBlend);
    CGxTex* deep = settings->GetTexture(FEL_TEX_DEEP, 0);
    CGxTex* shallow = settings->GetTexture(FEL_TEX_SHALLOW, 0);

    if (!normal || !deep || !shallow || !Liquid::CMaterialFel::s_vertexShader || !Liquid::CMaterialFel::s_pixelShader) {
        return;
    }

    g_theGxDevicePtr->RsPush();
    g_theGxDevicePtr->RsSet(GxRs_Culling, 0);
    g_theGxDevicePtr->RsSet(GxRs_Fog, 0);
    // HoT: retail fel tests depth without writing it and alpha blends, so decals on the surface only test the terrain under it.
    g_theGxDevicePtr->RsSet(GxRs_BlendingMode, GxBlend_Alpha);
    g_theGxDevicePtr->RsSet(GxRs_DepthWrite, 0);

    C44Matrix identity;
    const C44Matrix& world = geomFactory->SetTransform(const_cast<C44Matrix*>(transform)) ? identity : *transform;
    Liquid::SetShaderTransforms(cameraPos, world);

    CM2Lighting lighting(*bounds);
    environment->SelectLights(&lighting);
    Liquid::SetShaderLighting(lighting);

    FelVSConstants vs;
    vs.m_modelViewProj = Liquid::s_psConstants.m_modelViewProj;
    vs.m_worldFromCamera = world;
    vs.m_worldFromCamera.d0 -= cameraPos.x;
    vs.m_worldFromCamera.d1 -= cameraPos.y;
    vs.m_worldFromCamera.d2 -= cameraPos.z;

    // Retail scrolls the layers by the LiquidObject flow speed, the ADT loader does not keep that id, so they hold still like the flowless fel pits.
    float detailScale = settings->GetFloat(9);
    float detailOffset = static_cast<float>(settings->GetInt(2)) * 0.01f;
    float detailBlend = static_cast<float>(settings->GetInt(3)) * 0.01f;
    vs.m_uvTransforms[0] = UvTransform(settings->GetFloat(0), 0.0f, 0.0f);
    vs.m_uvTransforms[1] = UvTransform(settings->GetFloat(3), 0.0f, 0.0f);
    vs.m_uvTransforms[2] = UvTransform(settings->GetFloat(6), 0.0f, 0.0f);
    vs.m_uvTransforms[3] = UvTransform(detailScale * (1.0f + detailBlend), 0.0f, 0.0f);
    vs.m_uvTransforms[4] = UvTransform(detailScale * (1.0f - detailBlend), 0.0f, -detailOffset);

    FelPSConstants ps;
    ps.m_toSun = Vec4(-lighting.m_sunDir.x, -lighting.m_sunDir.y, -lighting.m_sunDir.z, FEL_SPEC_EXP);
    ps.m_ambient = Vec4(lighting.m_sunAmbient.x, lighting.m_sunAmbient.y, lighting.m_sunAmbient.z, 1.0f);
    ps.m_diffuse = Vec4(lighting.m_sunDiffuse.x, lighting.m_sunDiffuse.y, lighting.m_sunDiffuse.z, 1.0f);
    ps.m_specular = Vec4(lighting.m_sunSpecular.x, lighting.m_sunSpecular.y, lighting.m_sunSpecular.z, 1.0f);
    ps.m_fogColor = Liquid::s_psConstants.m_fogColor;
    ps.m_fog = Liquid::s_vsConstants.m_fog;
    ps.m_params0 = Vec4(settings->GetFloat(13), 0.0f, settings->GetFloat(14), settings->GetFloat(15));
    ps.m_params1 = Vec4(frameBlend, settings->GetFloat(16), settings->GetFloat(17), settings->GetInt(1) ? 1.0f : 0.0f);
    vs.m_depthCurve = Vec4(settings->m_coefficients[0], settings->m_coefficients[1], settings->m_coefficients[2], settings->m_coefficients[3]);

    // Retail fades the shore over Float[11] yards of scene depth, read from the scene copy or estimated from the height above the terrain.
    CGxTex* shore = settings->GetTexture(FEL_TEX_SHORE, 0);
    C44Matrix view;
    GxXformView(view);
    C3Vector forward(view.a2, view.b2, view.c2);
    float forwardLength = sqrtf(forward.x * forward.x + forward.y * forward.y + forward.z * forward.z);
    float fadeDepth = settings->GetFloat(11);
    forward = forwardLength > 0.0f ? forward * (1.0f / forwardLength) : C3Vector(0.0f, 0.0f, 1.0f);
    ps.m_shoreView = Vec4(forward.x, forward.y, forward.z, fadeDepth > 0.0f ? 1.0f / fadeDepth : 1.0f);
    CGxTex* sceneDepth = Liquid::SceneDepth();
    ps.m_shoreParams = Vec4(shore && (sceneDepth || geomFactory->HasTerrainDepth()) ? 1.0f : 0.0f, FEL_SHORE_HIDDEN_GAP, FEL_SHORE_MIN_V, FEL_SHORE_MAX_V);
    ps.m_sceneParams = Vec4(sceneDepth ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f);
    ps.m_scene = Liquid::SceneConstants();

    g_theGxDevicePtr->RsSet(GxRs_Texture0, deep);
    g_theGxDevicePtr->RsSet(GxRs_Texture1, shallow);
    g_theGxDevicePtr->RsSet(GxRs_Texture2, settings->GetTexture(FEL_TEX_SPECULAR, 0));
    g_theGxDevicePtr->RsSet(GxRs_Texture3, shore);
    g_theGxDevicePtr->RsSet(GxRs_Texture4, settings->GetTexture(FEL_TEX_EMISSIVE, 0));
    g_theGxDevicePtr->RsSet(GxRs_Texture5, normal);
    g_theGxDevicePtr->RsSet(GxRs_Texture6, normalNext);
    g_theGxDevicePtr->RsSet(GxRs_Texture7, sceneDepth);

    g_theGxDevicePtr->ShaderConstantsSet(GxSh_Vertex, 0, reinterpret_cast<const float*>(&vs), sizeof(vs) / sizeof(C4Vector));
    g_theGxDevicePtr->ShaderConstantsSet(GxSh_Pixel, 0, reinterpret_cast<const float*>(&ps), sizeof(ps) / sizeof(C4Vector));
    g_theGxDevicePtr->RsSet(GxRs_VertexShader, Liquid::CMaterialFel::s_vertexShader);
    g_theGxDevicePtr->RsSet(GxRs_PixelShader, Liquid::CMaterialFel::s_pixelShader);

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
