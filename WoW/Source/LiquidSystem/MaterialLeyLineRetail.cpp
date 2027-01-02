#include "Liquid.h"
#include <cmath>
#include <cstdint>
#include "Engine/Source/Gx/CGxDevice/CGxDevice.h"
#include "Engine/Source/Gx/CGxDevice/CGxShader.h"
#include "Engine/Source/Gx/Gx.h"
#include "Engine/Source/Os/TimeManager.h"
#include "Engine/Source/Storm/H/storm.h"
#include "WoW/Source/LiquidSystem/LiquidShaderCode.h"

static const float DEG_TO_RAD = 0.017453292f;

enum LeyLineTextureSlot : uint32_t {
    LEYLINE_TEX_DETAIL0 = 0,
    LEYLINE_TEX_DETAIL1 = 1,
    LEYLINE_TEX_NORMAL = 3,
};

struct LeyLineVSConstants {
    C44Matrix m_modelViewProj;
    C44Matrix m_worldFromCamera;
    C4Vector m_cameraPos;
    C4Vector m_detailFlow0;
    C4Vector m_detailFlow1;
    C4Vector m_bumpFlow;
    C4Vector m_depthCurve;
    C4Vector m_params;
};

struct LeyLinePSConstants {
    C4Vector m_baseColor;
    C4Vector m_flags;
    C4Vector m_fog;
    C4Vector m_fogColor;
    C4Vector m_scene;
};

CDataAllocator Liquid::s_leyLineRetailAllocator(sizeof(Liquid::CMaterialLeyLineRetail), 8);

int32_t Liquid::CMaterialLeyLineRetail::s_refCount;

CGxShader* Liquid::CMaterialLeyLineRetail::s_vertexShader;

CGxShader* Liquid::CMaterialLeyLineRetail::s_pixelShader;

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
    if (speed > 0.00001f && speed < 1000.0f) {
        uint32_t period = static_cast<uint32_t>(1000.0f / speed);
        return period ? static_cast<float>(timeMs % period) / static_cast<float>(period) : 0.0f;
    }

    if (speed < -0.00001f && speed > -1000.0f) {
        uint32_t period = static_cast<uint32_t>(-1000.0f / speed);
        return period ? 1.0f - static_cast<float>(timeMs % period) / static_cast<float>(period) : 0.0f;
    }

    return 0.0f;
}

// Retail's LiquidType12FlowMatrix, a uv scale from one float and a scroll along the angle of the next at the speed of the third.
static C4Vector FlowTransform(uint32_t timeMs, const Liquid::CMaterialSettings* settings, uint32_t first, float w) {
    float angle = settings->GetFloat(first + 1) * DEG_TO_RAD;
    float speed = settings->GetFloat(first + 2);
    return Vec4(settings->GetFloat(first), ScrollFraction(timeMs, cosf(angle) * speed), ScrollFraction(timeMs, sinf(angle) * speed), w);
}

Liquid::CMaterialLeyLineRetail::CMaterialLeyLineRetail() {
    if (Liquid::CMaterialLeyLineRetail::s_refCount++ == 0) {
        Liquid::CMaterialLeyLineRetail::s_vertexShader = Liquid::CreateBuiltInShader(GxSh_Vertex, "HoT_LiquidLeyLine", LiquidShaderCode::s_leyLineVertex, sizeof(LiquidShaderCode::s_leyLineVertex));
        Liquid::CMaterialLeyLineRetail::s_pixelShader = Liquid::CreateBuiltInShader(GxSh_Pixel, "HoT_LiquidLeyLine", LiquidShaderCode::s_leyLinePixel, sizeof(LiquidShaderCode::s_leyLinePixel));
    }
}

Liquid::CMaterialLeyLineRetail::~CMaterialLeyLineRetail() {
    if (Liquid::CMaterialLeyLineRetail::s_refCount-- == 1) {
        if (Liquid::CMaterialLeyLineRetail::s_vertexShader) {
            g_theGxDevicePtr->ShaderDestroy(Liquid::CMaterialLeyLineRetail::s_vertexShader);
            Liquid::CMaterialLeyLineRetail::s_vertexShader = nullptr;
        }

        if (Liquid::CMaterialLeyLineRetail::s_pixelShader) {
            g_theGxDevicePtr->ShaderDestroy(Liquid::CMaterialLeyLineRetail::s_pixelShader);
            Liquid::CMaterialLeyLineRetail::s_pixelShader = nullptr;
        }
    }
}

void Liquid::CMaterialLeyLineRetail::Release() {
    this->~CMaterialLeyLineRetail();
    Liquid::s_leyLineRetailAllocator.PutData(this, nullptr, 0);
}

Liquid::CMaterialLeyLineRetail* Liquid::CMaterialLeyLineRetail::Create() {
    void* mem = Liquid::s_leyLineRetailAllocator.GetData(0, ".?AVCMaterialLeyLineRetail@Liquid@@", SLOG_OBJECT);
    return mem ? new (mem) Liquid::CMaterialLeyLineRetail() : nullptr;
}

void Liquid::CMaterialLeyLineRetail::Render(Liquid::IEnvironment* environment, Liquid::IGeomFactory* geomFactory, Liquid::IWaveManager* waveManager, const C3Vector& cameraPos, const C44Matrix* transform, const CAaSphere* bounds, Liquid::CMaterialSettings* settings) {
    CGxTex* detail0 = settings->GetTexture(LEYLINE_TEX_DETAIL0, 0);
    CGxTex* detail1 = settings->GetTexture(LEYLINE_TEX_DETAIL1, 0);
    CGxTex* normals = settings->GetTexture(LEYLINE_TEX_NORMAL, 0);

    if (!detail0 || !detail1 || !normals || !Liquid::CMaterialLeyLineRetail::s_vertexShader || !Liquid::CMaterialLeyLineRetail::s_pixelShader) {
        return;
    }

    g_theGxDevicePtr->RsPush();
    g_theGxDevicePtr->RsSet(GxRs_Culling, 0);
    g_theGxDevicePtr->RsSet(GxRs_Fog, 0);
    // HoT: retail ley lines test depth without writing it and alpha blend over the scene they refract.
    g_theGxDevicePtr->RsSet(GxRs_BlendingMode, GxBlend_Alpha);
    g_theGxDevicePtr->RsSet(GxRs_DepthWrite, 0);

    C44Matrix identity;
    const C44Matrix& world = geomFactory->SetTransform(const_cast<C44Matrix*>(transform)) ? identity : *transform;
    Liquid::SetShaderTransforms(cameraPos, world);

    uint32_t timeMs = OsGetAsyncTimeMs();

    LeyLineVSConstants vs;
    vs.m_modelViewProj = Liquid::s_psConstants.m_modelViewProj;
    vs.m_worldFromCamera = world;
    vs.m_worldFromCamera.d0 -= cameraPos.x;
    vs.m_worldFromCamera.d1 -= cameraPos.y;
    vs.m_worldFromCamera.d2 -= cameraPos.z;
    vs.m_cameraPos = Vec4(cameraPos.x, cameraPos.y, cameraPos.z, 0.0f);
    // Retail also adds the LiquidObject flow to these, the ADT loader does not keep that id.
    vs.m_detailFlow0 = FlowTransform(timeMs, settings, 3, 0.0f);
    vs.m_detailFlow1 = FlowTransform(timeMs, settings, 6, 0.0f);
    vs.m_bumpFlow = FlowTransform(timeMs, settings, 10, settings->GetFloat(13) * 32.0f);
    vs.m_depthCurve = Vec4(settings->m_coefficients[0], settings->m_coefficients[1], settings->m_coefficients[2], settings->m_coefficients[3]);
    vs.m_params = Vec4(settings->GetFloat(9), 0.0f, 0.0f, 0.0f);

    CGxTex* sceneColor = Liquid::SceneColor();
    CGxTex* sceneDepth = Liquid::SceneDepth();
    const CImVector& base = settings->m_colors[1];

    LeyLinePSConstants ps;
    ps.m_baseColor = Vec4(base.r / 255.0f, base.g / 255.0f, base.b / 255.0f, 0.0f);
    ps.m_flags = Vec4(settings->GetFloat(15), sceneColor ? 1.0f : 0.0f, sceneDepth ? 1.0f : 0.0f, geomFactory->HasTerrainDepth() ? 1.0f : 0.0f);
    ps.m_fog = Liquid::s_vsConstants.m_fog;
    ps.m_fogColor = Liquid::s_psConstants.m_fogColor;
    ps.m_scene = Liquid::SceneConstants();

    g_theGxDevicePtr->RsSet(GxRs_Texture0, detail0);
    g_theGxDevicePtr->RsSet(GxRs_Texture1, detail1);
    g_theGxDevicePtr->RsSet(GxRs_Texture2, normals);
    g_theGxDevicePtr->RsSet(GxRs_Texture3, sceneColor);
    g_theGxDevicePtr->RsSet(GxRs_Texture4, sceneDepth);

    g_theGxDevicePtr->ShaderConstantsSet(GxSh_Vertex, 0, reinterpret_cast<const float*>(&vs), sizeof(vs) / sizeof(C4Vector));
    g_theGxDevicePtr->ShaderConstantsSet(GxSh_Pixel, 0, reinterpret_cast<const float*>(&ps), sizeof(ps) / sizeof(C4Vector));
    g_theGxDevicePtr->RsSet(GxRs_VertexShader, Liquid::CMaterialLeyLineRetail::s_vertexShader);
    g_theGxDevicePtr->RsSet(GxRs_PixelShader, Liquid::CMaterialLeyLineRetail::s_pixelShader);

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
