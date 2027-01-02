#include "Liquid.h"
#include "Engine/Source/Gx/CGxDevice/CGxDevice.h"
#include "Engine/Source/Gx/Gx.h"

// HoT: the scene behind the transparent liquids, copied once a frame before the first retail liquid draws, the way retail reads its linear depth target.
static CGxTex* s_sceneDepth = nullptr;
static CGxTex* s_sceneColor = nullptr;
static C2iVector s_sceneSize = { 0, 0 };
static int32_t s_sceneFrame = -1;
static bool s_sceneDepthValid = false;
static bool s_sceneColorValid = false;

static void SceneTargetCallback(EGxTexCommand command, uint32_t width, uint32_t height, uint32_t depth, uint32_t mipLevel, void* userArg, uint32_t& texelStrideInBytes, const void*& texels) {
}

static void DestroySceneTargets() {
    if (s_sceneDepth) {
        GxTexDestroy(s_sceneDepth);
        s_sceneDepth = nullptr;
    }

    if (s_sceneColor) {
        GxTexDestroy(s_sceneColor);
        s_sceneColor = nullptr;
    }

    s_sceneFrame = -1;
    s_sceneDepthValid = false;
    s_sceneColorValid = false;
}

static bool SceneTarget(CGxTex*& texture, EGxTexFormat format, EGxTexFilter filter) {
    if (texture) {
        return true;
    }

    if (!g_theGxDevicePtr->m_caps.m_rttFormat[format]) {
        return false;
    }

    CGxTexFlags flags(filter, 0, 0, 0, 0, 1, 1, 0, 0, 0);

    if (!GxTexCreate(static_cast<uint32_t>(s_sceneSize.x), static_cast<uint32_t>(s_sceneSize.y), format, flags, nullptr, SceneTargetCallback, texture) || !texture) {
        texture = nullptr;
        return false;
    }

    return true;
}

void Liquid::PrepareScene(bool wantColor) {
    if (s_sceneFrame == g_theGxDevicePtr->m_frameCount && (!wantColor || s_sceneColorValid)) {
        return;
    }

    bool sameFrame = s_sceneFrame == g_theGxDevicePtr->m_frameCount;
    CGxTex* renderTarget = nullptr;
    g_theGxDevicePtr->DeviceGetRenderTarget(GxBuffers_Color, renderTarget);
    C2iVector size = g_theGxDevicePtr->m_format.m_size;

    if (renderTarget || size.x <= 0 || size.y <= 0) {
        s_sceneDepthValid = false;
        s_sceneColorValid = false;
        s_sceneFrame = g_theGxDevicePtr->m_frameCount;
        return;
    }

    if (size.x != s_sceneSize.x || size.y != s_sceneSize.y) {
        DestroySceneTargets();
        s_sceneSize = size;
        sameFrame = false;
    }

    if (!sameFrame) {
        s_sceneDepthValid = SceneTarget(s_sceneDepth, GxTex_R32F, GxTex_Nearest) && g_theGxDevicePtr->DeviceCopySceneDepth(s_sceneDepth);
        s_sceneColorValid = false;
    }

    if (wantColor) {
        s_sceneColorValid = SceneTarget(s_sceneColor, GxTex_Argb8888, GxTex_Linear) && GxTexStretch(s_sceneColor, nullptr, nullptr, 0, 0);
    }

    s_sceneFrame = g_theGxDevicePtr->m_frameCount;
}

CGxTex* Liquid::SceneDepth() {
    return s_sceneDepthValid && s_sceneFrame == g_theGxDevicePtr->m_frameCount ? s_sceneDepth : nullptr;
}

CGxTex* Liquid::SceneColor() {
    return s_sceneColorValid && s_sceneFrame == g_theGxDevicePtr->m_frameCount ? s_sceneColor : nullptr;
}

// x and y turn VPOS into the copies' uv, z and w turn a stored depth d into view depth as w / (d - z).
C4Vector Liquid::SceneConstants() {
    const C44Matrix& projection = g_theGxDevicePtr->m_projNative;
    float c3 = projection.c3 != 0.0f ? projection.c3 : 1.0f;

    C4Vector constants;
    constants.x = s_sceneSize.x > 0 ? 1.0f / static_cast<float>(s_sceneSize.x) : 0.0f;
    constants.y = s_sceneSize.y > 0 ? 1.0f / static_cast<float>(s_sceneSize.y) : 0.0f;
    constants.z = projection.c2 / c3;
    constants.w = projection.d2 / c3;
    return constants;
}

void Liquid::DestroyScene() {
    DestroySceneTargets();
}
