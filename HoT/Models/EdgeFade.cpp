#include <cstdio>
#include <cstring>
#include "HoT/Models/EdgeFade.h"
#include "Engine/Source/Gx/CGxDevice/CGxDevice.h"
#include "Engine/Source/Gx/CGxDevice/CGxShader.h"
#include "Engine/Source/Gx/Gx.h"
#include "Engine/Source/ShaderEffect/ShaderEffect.h"
#include "HoT/Models/EdgeFadeShaderCode.h"
#include "HoT/Models/ModernM2.h"

namespace HoT::Models {

static const uint32_t EDGE_FADE_CONSTANT = 240;

static CGxDevice* s_registeredDevice = nullptr;
static bool s_available = false;

static bool DeviceSupportsEdgeFade() {
    if (!CShaderEffect::s_enableShaders || !g_theGxDevicePtr) {
        return false;
    }

    EGxApi api = g_theGxDevicePtr->DeviceApi();

    if (api != GxApi_D3d9 && api != GxApi_D3d9Ex) {
        return false;
    }

    const CGxCaps& caps = g_theGxDevicePtr->Caps();
    return caps.m_shaderTargets[GxSh_Vertex] >= GxShVS_vs_3_0 && caps.m_shaderTargets[GxSh_Pixel] >= GxShPS_ps_3_0;
}

// Puts every permutation in the device shader list under the name ShaderCreate looks up, holding one reference so it never reloads from disk.
static void RegisterShaders() {
    char name[128];

    for (const EdgeFadeShaderCode::Family& family : EdgeFadeShaderCode::s_families) {
        for (uint32_t i = 0; i < 90; i++) {
            sprintf(name, "%s:%u", family.m_name, i);
            CGxShader* shader = g_theGxDevicePtr->m_shaderList[GxSh_Vertex].Ptr(name);

            if (!shader) {
                shader = g_theGxDevicePtr->m_shaderList[GxSh_Vertex].New(name, 0, 0);
                shader->m_target = GxSh_Vertex;
                shader->m_code.SetCount(family.m_permutations[i].m_size);
                memcpy(shader->m_code.m_data, family.m_permutations[i].m_code, family.m_permutations[i].m_size);
                shader->m_loaded = 0;
            }

            shader->m_refCount++;
        }
    }
}

const char* EdgeFadeVertexShader(const char* stockName) {
    if (s_registeredDevice != g_theGxDevicePtr) {
        s_registeredDevice = g_theGxDevicePtr;
        s_available = DeviceSupportsEdgeFade();

        if (s_available) {
            RegisterShaders();
        }
    }

    if (!s_available) {
        return stockName;
    }

    for (const EdgeFadeShaderCode::Family& family : EdgeFadeShaderCode::s_families) {
        if (!strcmp(stockName, family.m_stockName)) {
            return family.m_name;
        }
    }

    return stockName;
}

void SetEdgeFadeConstants(const ModernModel* model, const M2Batch* batch, int32_t fadeColor) {
    float params[3];
    EdgeFadeParams(model, batch, params);

    // Retail ramps the facing linearly from params[1] to params[0] and raises it to params[2].
    float range = params[0] - params[1];

    if (range < 1.0e-6f && range > -1.0e-6f) {
        range = 1.0e-6f;
    }

    float exponent = params[2] > 0.0f ? params[2] : 1.0f;
    float constants[4] = { params[1], 1.0f / range, exponent, fadeColor ? 1.0f : 0.0f };
    GxShaderConstantsSet(GxSh_Vertex, EDGE_FADE_CONSTANT, constants, 1);
}

}
