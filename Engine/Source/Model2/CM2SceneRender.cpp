#include <atomic>
#include <cmath>
#include <cstdint>
#include "Engine/Source/Model2/CM2SceneRender.h"
#include "HoT/Profiler/Profiler.h"
#include "Engine/Source/Gx/CGxBuf.h"
#include "Engine/Source/Gx/CGxDevice/CGxDevice.h"
#include "Engine/Source/Gx/Gx.h"
#include "Engine/Source/Model2/M2Cache.h"
#include "Engine/Source/Model2/M2Light.h"
#include "Engine/Source/Model2/M2Model.h"
#include "Engine/Source/Model2/M2Scene.h"
#include "Engine/Source/Model2/M2Shared.h"
#include "Engine/Source/Services/ParticleSystem2.h"
#include "Engine/Source/Services/RibbonEmitter.h"
#include "Engine/Source/Services/Texture.h"
#include "Engine/Source/ShaderEffect/ShaderEffect.h"
#include "Engine/Source/ShaderEffect/ShaderEffectManager.h"
#include "Engine/Source/ShaderEffect/ShadowCache.h"
#include "Engine/Source/Storm/H/storm.h"
#include "Engine/Source/Tempest/C4Vector.h"
#include "Engine/Source/Tempest/CMath.h"
#include "Engine/Source/Tempest/CImVector.h"
#include "HoT/Models/EdgeFade.h"
#include "HoT/Models/ModernM2.h"

// STATIC: 0x00A45390
// HoT: the modern BlendAdd and Screen blends fog like the additive blends.
const uint32_t s_fogModes[M2BLEND_COUNT] = { 1, 1, 1, 2, 2, 3, 4, 2, 2 };

// STATIC: 0x00AF58A8
static C44Matrix s_identity;

static bool IsMirrored(const CM2Model* model, bool viewMirrored) {
    return model && (model->m_matrixF4.Determinant() < 0.0f) != viewMirrored;
}

// VERIFY: 6a3520ef manual
// OFFSET: 0x0081F330
CM2SceneRender::CM2SceneRender(CM2Scene* scene) {
    this->m_scene = scene;
    this->m_cache = scene->m_cache;
    this->m_prevElement = nullptr;
    this->m_curElement = nullptr;
    this->m_prevType = M2_ELEMENT_UNSET;
    this->m_curType = M2_ELEMENT_UNSET;
    this->m_prevModel = nullptr;
    this->m_curModel = nullptr;
    this->m_prevShared = nullptr;
    this->m_curShared = nullptr;
    this->m_data = nullptr;
    this->m_prevLighting = nullptr;
    this->m_curLighting = nullptr;
    this->m_prevLocalLighting = 0;
    this->m_curLocalLighting = 0;
    this->m_prevFogMode = FOG_UNSET;
    this->m_curFogMode = FOG_UNSET;
    this->m_prevBatch = nullptr;
    this->m_curBatch = nullptr;
    this->m_prevSkinSection = nullptr;
    this->m_curSkinSection = nullptr;
    this->m_prevMaterial = nullptr;
    this->m_curMaterial = nullptr;
    this->m_defaultMaterial.m_flags = M2Material::NONE;
    this->m_defaultMaterial.m_blendMode = M2BLEND_OPAQUE;
    this->m_particleEffect = CShaderEffectManager::GetEffect("Particle");
    this->m_particleUnlitEffect = CShaderEffectManager::GetEffect("Particle_Unlit");
    this->m_projectedModModEffect = CShaderEffectManager::GetEffect("Projected_ModMod");
    this->m_projectedModModUnlitEffect = CShaderEffectManager::GetEffect("Projected_ModMod_Unlit");
    this->m_projectedModAddEffect = CShaderEffectManager::GetEffect("Projected_ModAdd");
    this->m_projectedModAddUnlitEffect = CShaderEffectManager::GetEffect("Projected_ModAdd_Unlit");
}

// VERIFY: 43a75437 manual
// OFFSET: 0x0081F450
void CM2SceneRender::SetupTextures() {
    if (this->m_curType > M2_ELEMENT_DOODAD_BATCH) {
        for (uint32_t i = 0; i < 2; i++) {
            g_theGxDevicePtr->RsSet(static_cast<EGxRenderState>(GxRs_Texture0 + i), nullptr);
            CShaderEffect::SetTexMtx_Identity(i);
        }

        return;
    }

    M2Batch* batch = this->m_curBatch;
    uint32_t count = batch->m_textureCount;
    int32_t envSecond;

    if (!CShaderEffect::s_enableShaders) {
        if (batch->m_shader & M2Batch::SPECIAL) {
            count = 1;
        }

        envSecond = 0;
    } else {
        envSecond = (batch->m_shader & M2Batch::TEX_COORD_1) && count == 1;
    }

    uint32_t i = 0;

    if (count) {
        uint32_t shift = 4;

        do {
            uint32_t combo = this->m_data->m_textureCombos[i + this->m_curBatch->m_textureComboIndex];
            CGxTex* gxTex = nullptr;
            CTexture* texture;

            if (combo < this->m_data->m_textures.m_count && (texture = this->m_curModel->m_textures[combo]) != nullptr) {
                gxTex = TextureGetGxTex(texture, 1, nullptr);

                if (gxTex) {
                    uint32_t flags = this->m_data->m_textures[combo].m_flags;
                    GxTexSetWrap(gxTex, static_cast<EGxTexWrapMode>(flags & 1), static_cast<EGxTexWrapMode>((flags >> 1) & 1));
                }
            }

            g_theGxDevicePtr->RsSet(static_cast<EGxRenderState>(GxRs_Texture0 + i), gxTex);

            uint32_t transform = this->m_data->m_textureTransformCombos[i + this->m_curBatch->m_textureTransformComboIndex];
            uint32_t stage = envSecond ? 1 : i;
            uint16_t shader = this->m_curBatch->m_shader;

            if ((shader & M2Batch::SPECIAL) || !((shader >> shift) & M2COMBINER_ENVMAP)) {
                if (transform >= this->m_data->m_textureTransforms.m_count) {
                    CShaderEffect::SetTexMtx_Identity(stage);
                } else {
                    CShaderEffect::SetTexMtx(this->m_curModel->m_textureMatrices[transform], stage);
                }
            } else {
                CShaderEffect::SetTexMtx_SphereMap(stage);
            }

            shift -= 4;
            i++;
        } while (i < count);

        if (i >= 2) {
            return;
        }
    }

    do {
        g_theGxDevicePtr->RsSet(static_cast<EGxRenderState>(GxRs_Texture0 + i), nullptr);
        i++;
    } while (i < 2);
}

// VERIFY: 64c8b0c5 manual
// OFFSET: 0x0081F620
void CM2SceneRender::SetupBillboardView(const C3Vector& position) {
    C44Matrix view = this->m_scene->m_view;
    view.Translate(position);
    g_theGxDevicePtr->XformSetView(view);

    CGxMatrixStack& world = g_theGxDevicePtr->m_xforms[GxXform_World];
    world.m_dirty = 1;
    world.m_flags[world.m_level] &= ~CGxMatrixStack::F_Identity;
    world.m_mtx[world.m_level] = s_identity;
}

// VERIFY: 83b1c9c6 manual
// OFFSET: 0x0081F6A0
void CM2SceneRender::EndFixed() {
    g_theGxDevicePtr->RsPop();
    g_theGxDevicePtr->XformSetView(s_identity);

    CGxMatrixStack& world = g_theGxDevicePtr->m_xforms[GxXform_World];
    world.m_dirty = 1;
    world.m_flags[world.m_level] &= ~CGxMatrixStack::F_Identity;
    world.m_mtx[world.m_level] = s_identity;
}

// VERIFY: fc4925ef auto
// OFFSET: 0x0081F700
void CM2SceneRender::SetBatchVertices(int32_t sharedVertices) {
    if (CShaderEffect::s_enableShaders) {
        if (this->m_curType != this->m_prevType || this->m_curShared != this->m_prevShared) {
            this->m_curShared->SetVertices(0);
        }

        return;
    }

    uint32_t env = this->m_curBatch->m_shader & M2Batch::TEX_COORD_1;
    int32_t sameEnv = this->m_prevBatch && env == (this->m_prevBatch->m_shader & M2Batch::TEX_COORD_1);

    if (sharedVertices) {
        if (this->m_curType != this->m_prevType || this->m_curShared != this->m_prevShared || !sameEnv) {
            this->m_curShared->SetVertices(env != 0);
        }
    } else if (this->m_curType != this->m_prevType || this->m_curModel != this->m_prevModel || this->m_curSkinSection != this->m_prevSkinSection || !sameEnv) {
        if (this->m_curBatch->m_flags & M2Batch::MULTI_SAMPLE_VERTICES) {
            this->m_curModel->SetVerticesMultiSample(this->m_curElement->m_flags & M2Element::OPTIMIZED, this->m_curSkinSection);
        } else {
            this->m_curModel->SetVertices(this->m_curElement->m_flags & M2Element::OPTIMIZED, this->m_curSkinSection, env != 0);
        }
    }
}

// VERIFY: 8bd7c1b0 auto
// OFFSET: 0x0081F800
int32_t CM2SceneRender::LightingColorsMatch(const CM2Lighting* a, const CM2Lighting* b) {
    return fabsf(a->m_sunAmbient.x - b->m_sunAmbient.x) < 0.0039215689f && fabsf(a->m_sunAmbient.y - b->m_sunAmbient.y) < 0.0039215689f && fabsf(a->m_sunAmbient.z - b->m_sunAmbient.z) < 0.0039215689f && fabsf(a->m_sunDiffuse.x - b->m_sunDiffuse.x) < 0.0039215689f && fequalz(a->m_sunDiffuse.y, b->m_sunDiffuse.y, 0.0039215689f) && fequalz(a->m_sunDiffuse.z, b->m_sunDiffuse.z, 0.0039215689f);
}

// VERIFY: 702a8f8e manual
// OFFSET: 0x0081FB10
void CM2SceneRender::SetupLighting() {
    M2Material* material = this->m_curMaterial;
    int32_t localLighting = !(material->m_flags & M2Material::UNLIT) && s_localLighting[material->m_blendMode];
    uint32_t shadow = this->m_curElement->m_shadowValue;

    this->m_curLocalLighting = localLighting;

    // FIX: plain and doodad batches reuse the previous batch's lighting setup when nothing it depends on changed
    if (!((this->m_curType == 0 || this->m_curType == 2) && this->m_curType == this->m_prevType && this->m_curLighting == this->m_prevLighting && localLighting == this->m_prevLocalLighting)) {
        CShaderEffect::SetLocalLighting(this->m_curLighting, localLighting, nullptr);
    }
    CShaderEffect::s_shadowValue = shadow;

    uint32_t fogMode;

    if ((this->m_curMaterial->m_flags & M2Material::UNFOGGED) || this->m_curLighting->m_fogScale <= 0.0f) {
        fogMode = FOG_DISABLED;
    } else {
        fogMode = s_fogModes[this->m_curMaterial->m_blendMode];
    }

    this->m_curFogMode = fogMode;

    if (fogMode) {
        uint32_t color = 0;

        switch (fogMode) {
            case FOG_LIGHTING_COLOR: {
                const C3Vector& fogColor = this->m_curLighting->m_fogColor;
                uint8_t b = fogColor.z > 0.0f ? static_cast<uint8_t>(static_cast<int64_t>(fogColor.z < 1.0f ? fogColor.z * 255.0f + 0.5f : 255.0f)) : 0;
                uint8_t g = fogColor.y > 0.0f ? static_cast<uint8_t>(static_cast<int64_t>(1.0f > fogColor.y ? fogColor.y * 255.0f + 0.5f : 255.0f)) : 0;
                uint8_t r = 0.0f < fogColor.x ? static_cast<uint8_t>(static_cast<int64_t>(1.0f > fogColor.x ? 255.0f * fogColor.x + 0.5f : 255.0f)) : 0;
                color = 0xFF000000 | (r << 16) | (g << 8) | b;
                break;
            }
            case FOG_BLACK:
                color = 0;
                break;
            case FOG_WHITE:
                color = 0xFFFFFF;
                break;
            case FOG_GRAY:
                color = 0x808080;
                break;
            default:
                break;
        }

        CShaderEffect::SetFogParams(this->m_curLighting->m_fogStart, this->m_curLighting->m_fogEnd, this->m_curLighting->m_fogDensity, *reinterpret_cast<CImVector*>(&color));
        CShaderEffect::SetFogEnabled(1);
    } else {
        CShaderEffect::SetFogEnabled(0);
    }

    if (this->m_curType == this->m_prevType && this->m_curModel == this->m_prevModel && this->m_curLighting == this->m_prevLighting && !((this->m_curElement->m_flags ^ this->m_prevElement->m_flags) & M2Element::LIQUID_CLIP)) {
        return;
    }

    if (this->m_curElement->m_flags & M2Element::LIQUID_CLIP) {
        C4Vector plane;
        plane.x = this->m_curLighting->m_liquidPlane.n.x;
        plane.y = this->m_curLighting->m_liquidPlane.n.y;
        plane.z = this->m_curLighting->m_liquidPlane.n.z;
        plane.w = this->m_curLighting->m_liquidPlane.d;

        if (g_theGxDevicePtr->DeviceApi() && CShaderEffect::s_enableShaders) {
            plane = plane * this->m_matrix;
        }

        if (this->m_pass == M2PASS_2) {
            plane.x = -plane.x;
            plane.y = -plane.y;
            plane.z = -plane.z;
            plane.w = -plane.w;
        }

        g_theGxDevicePtr->ClipPlaneSet(0, *reinterpret_cast<C4Plane*>(&plane));
        GxRsSet(GxRs_ClipPlaneMask, 1);
    } else {
        GxRsSet(GxRs_ClipPlaneMask, 0);
    }
}

// VERIFY: 767b92a0 manual
// OFFSET: 0x0081FE90
void CM2SceneRender::SetupMaterial() {
    if (this->m_curType != this->m_prevType || this->m_curMaterial != this->m_prevMaterial || ((this->m_prevElement->m_flags ^ this->m_curElement->m_flags) & M2Element::DEPTH_ONLY) || this->m_prevElement->m_alpha != this->m_curElement->m_alpha) {
        int32_t blend;

        if (this->m_curElement->m_flags & M2Element::DEPTH_ONLY) {
            blend = this->m_curMaterial->m_blendMode == M2BLEND_ALPHA_KEY;
        } else {
            blend = s_blendModes[this->m_pass][this->m_curMaterial->m_blendMode];
        }

        GxRsSet(GxRs_ColorWrite, (this->m_curElement->m_flags & M2Element::DEPTH_ONLY) ? 0 : 15);
        GxRsSet(GxRs_BlendingMode, blend);

        float alphaRef;

        if (this->m_curMaterial->m_blendMode == M2BLEND_OPAQUE) {
            alphaRef = 0.0f;
        } else if (this->m_curMaterial->m_blendMode == M2BLEND_ALPHA_KEY) {
            // HoT: modern alpha key textures are authored for a half coverage reference.
            alphaRef = this->m_curElement->m_alpha * (this->m_curModel->m_shared->m_modern ? 0.5f : 0.87843138f);
        } else {
            alphaRef = 0.0039215689f;
        }

        CShaderEffect::SetAlphaRef(alphaRef);
    }

    bool materialChanged = this->m_curType != this->m_prevType || this->m_curMaterial != this->m_prevMaterial;

    // HoT: a mirrored model winds its triangles the other way, so it culls the other side.
    if (materialChanged || this->m_curModel != this->m_prevModel) {
        bool viewMirrored = this->m_scene->m_view.Determinant() < 0.0f;
        bool mirrored = IsMirrored(this->m_curModel, viewMirrored);

        if (materialChanged || mirrored != IsMirrored(this->m_prevModel, viewMirrored)) {
            GxRsSet(GxRs_Culling, (this->m_curMaterial->m_flags & M2Material::TWO_SIDED) ? 0 : (mirrored ? 2 : 1));
        }
    }

    if (materialChanged) {
        GxRsSet(GxRs_DepthTest, !(this->m_curMaterial->m_flags & M2Material::NO_DEPTH_TEST));
        GxRsSet(GxRs_DepthWrite, !(this->m_curMaterial->m_flags & M2Material::NO_DEPTH_WRITE));
    }

    float scale = 1.0f;

    if (!CShaderEffect::s_enableShaders && this->m_curType != M2_ELEMENT_DOODAD_BATCH) {
        int32_t normalize;

        if (this->m_curType > M2_ELEMENT_DOODAD_BATCH) {
            const C44Matrix& matrix = this->m_curModel->m_matrixF4;
            normalize = fabsf(matrix.a2 * matrix.a2 + matrix.a1 * matrix.a1 + matrix.a0 * matrix.a0 - 1.0f) > 0.001f;
            GxRsSet(GxRs_NormalizeNormals, normalize);
        } else if (this->m_curSkinSection->m_boneCount != 1) {
            GxRsSet(GxRs_NormalizeNormals, 1);
        } else {
            const C44Matrix& bone = this->m_curModel->m_boneMatrices[this->m_data->m_boneCombos[this->m_curSkinSection->m_boneComboIndex]];
            normalize = fabsf(bone.a2 * bone.a2 + bone.a1 * bone.a1 + bone.a0 * bone.a0 - 1.0f) > 0.001f;
            GxRsSet(GxRs_NormalizeNormals, normalize);
        }

        scale = 1.0f;
    }

    M2Element* element = this->m_curElement;

    if (element->m_type > M2_ELEMENT_DOODAD_BATCH) {
        if (this->m_curType != this->m_prevType || this->m_prevElement->m_alpha != element->m_alpha) {
            C4Vector diffuse;
            diffuse.x = scale;
            diffuse.y = scale;
            diffuse.z = scale;
            diffuse.w = element->m_alpha;
            CShaderEffect::SetDiffuse(diffuse);

            C4Vector emissive;
            emissive.x = 0.0f;
            emissive.y = 0.0f;
            emissive.z = 0.0f;
            emissive.w = 0.0f;
            CShaderEffect::SetEmissive(emissive);
        }

        return;
    }

    if (this->m_curType == this->m_prevType && this->m_curShared == this->m_prevShared && this->m_curLocalLighting == this->m_prevLocalLighting && this->m_curMaterial->m_blendMode == this->m_prevMaterial->m_blendMode && this->m_prevBatch && this->m_curBatch->m_colorIndex == this->m_prevBatch->m_colorIndex && this->m_prevElement->m_alpha == element->m_alpha) {
        if (!(this->m_curModel->m_diffuseColor != this->m_prevModel->m_diffuseColor) && !(this->m_curModel->m_emissiveColor != this->m_prevModel->m_emissiveColor)) {
            return;
        }

        scale = 1.0f;
        element = this->m_curElement;
    }

    C3Vector diffuse = this->m_curModel->m_diffuseColor;
    C3Vector emissive = this->m_curModel->m_emissiveColor;
    M2BLEND blend = this->m_curMaterial->m_blendMode;

    if (blend == M2BLEND_MOD || blend == M2BLEND_MOD2X) {
        if (blend == M2BLEND_MOD2X) {
            scale = 0.5f;
        }

        diffuse.x = 0.0f;
        diffuse.y = 0.0f;
        diffuse.z = 0.0f;
        emissive.x = scale;
        emissive.y = scale;
        emissive.z = scale;
    } else {
        uint32_t colorIndex = this->m_curBatch->m_colorIndex;

        if (colorIndex < this->m_data->m_colors.m_count) {
            const C3Vector& color = this->m_curModel->m_colors[colorIndex].m_colorTrack.m_currentValue;
            diffuse.x = color.x * diffuse.x;
            diffuse.y = color.y * diffuse.y;
            diffuse.z = color.z * diffuse.z;
        }

        if (!this->m_curLocalLighting) {
            emissive.x = emissive.x + diffuse.x;
            emissive.y = emissive.y + diffuse.y;
            emissive.z = emissive.z + diffuse.z;
            diffuse.x = 0.0f;
            diffuse.y = 0.0f;
            diffuse.z = 0.0f;
        }
    }

    C4Vector color;
    color.x = diffuse.x;
    color.y = diffuse.y;
    color.z = diffuse.z;
    color.w = element->m_alpha;
    CShaderEffect::SetDiffuse(color);

    color.x = emissive.x;
    color.y = emissive.y;
    color.z = emissive.z;
    color.w = 0.0f;
    CShaderEffect::SetEmissive(color);
}

// VERIFY: aeedaf63 manual
// OFFSET: 0x008203B0
void CM2SceneRender::DrawBatch() {
    DebugLog("Batch: model=%s index=%d", this->m_curModel->m_shared->m_fileNameWithoutPath, this->m_curElement->m_index);

    M2Element* element = this->m_curElement;
    this->m_curBatch = element->m_batch;
    this->m_curSkinSection = element->m_skinSection;
    this->m_curMaterial = &this->m_data->m_materials[this->m_curBatch->m_materialIndex];
    element->m_effect->SetCurrent();

    this->SetupLighting();
    this->SetupMaterial();
    this->SetupTextures();

    if (CShaderEffect::s_enableShaders && (this->m_curType != this->m_prevType || this->m_curModel != this->m_prevModel || this->m_curSkinSection->m_boneComboIndex != this->m_prevSkinSection->m_boneComboIndex)) {
        float* constants = g_theGxDevicePtr->ShaderConstantsLock(GxSh_Vertex) + 31 * 4;

        for (uint32_t i = 0; i < this->m_curSkinSection->m_boneCount; i++) {
            const C44Matrix& bone = this->m_curModel->m_boneMatrices[this->m_data->m_boneCombos[i + this->m_curSkinSection->m_boneComboIndex]];
            constants[0] = bone.a0;
            constants[1] = bone.b0;
            constants[2] = bone.c0;
            constants[3] = bone.d0;
            constants[4] = bone.a1;
            constants[5] = bone.b1;
            constants[6] = bone.c1;
            constants[7] = bone.d1;
            constants[8] = bone.a2;
            constants[9] = bone.b2;
            constants[10] = bone.c2;
            constants[11] = bone.d2;
            constants += 12;
        }

        g_theGxDevicePtr->ShaderConstantsUnlock(GxSh_Vertex, 31, 3 * this->m_curSkinSection->m_boneCount);
    }

    if (this->m_curElement->m_flags & M2Element::OPTIMIZED) {
        if (this->m_curType != this->m_prevType || this->m_curModel != this->m_prevModel) {
            this->m_curModel->SetIndices();
        }
    } else if (this->m_curType != this->m_prevType || this->m_curShared != this->m_prevShared || (this->m_prevElement->m_flags & M2Element::OPTIMIZED)) {
        this->m_curShared->SetIndices();
    }

    int32_t sharedVertices = this->m_curModel->m_shared->m_data->m_bones.m_count == 1 && (this->m_cache->m_flags & CM2Cache::CACHE_SINGLE_BONE_SHARED_VERTICES);
    this->SetBatchVertices(sharedVertices);
    CShaderEffect::SetShaders(this->m_curElement->m_vertexPermute, this->m_curElement->m_pixelPermute);

    if (CShaderEffect::s_enableShaders && (this->m_curBatch->m_flags & M2Batch::EDGE_FADE)) {
        HoT::Models::SetEdgeFadeConstants(this->m_curShared->m_modern, this->m_curBatch, this->m_curMaterial->m_blendMode == M2BLEND_NO_ALPHA_ADD);
    }

    // HoT: pulls a decal lying on liquid toward the camera by a hair of depth, so the surface under it cannot win the depth test.
    bool liquidDecal = (this->m_curElement->m_flags & M2Element::LIQUID_DECAL) != 0;

    if (liquidDecal) {
        GxRsSet(GxRs_PolygonOffset, 0.00001f);
    }

    CGxBatch batch;
    batch.m_primType = GxPrim_Triangles;
    batch.m_start = this->m_curSkinSection->m_indexStart;
    batch.m_count = this->m_curSkinSection->m_indexCount;

    if (CShaderEffect::s_enableShaders) {
        batch.m_minIndex = this->m_curSkinSection->m_vertexStart;
        batch.m_maxIndex = this->m_curSkinSection->m_vertexCount + this->m_curSkinSection->m_vertexStart - 1;
        g_theGxDevicePtr->Draw(&batch, 1);
    } else if (sharedVertices) {
        CGxMatrixStack& world = g_theGxDevicePtr->m_xforms[GxXform_World];
        world.m_dirty = 1;
        world.m_flags[world.m_level] &= ~CGxMatrixStack::F_Identity;
        world.m_mtx[world.m_level] = this->m_curModel->m_boneMatrices[0];

        batch.m_minIndex = this->m_curSkinSection->m_vertexStart;
        batch.m_maxIndex = this->m_curSkinSection->m_vertexCount + this->m_curSkinSection->m_vertexStart - 1;
        g_theGxDevicePtr->Draw(&batch, 1);

        CGxMatrixStack& restore = g_theGxDevicePtr->m_xforms[GxXform_World];
        restore.m_dirty = 1;
        restore.m_flags[restore.m_level] &= ~CGxMatrixStack::F_Identity;
        restore.m_mtx[restore.m_level] = s_identity;
    } else {
        batch.m_minIndex = 0;
        batch.m_maxIndex = this->m_curSkinSection->m_vertexCount - 1;
        g_theGxDevicePtr->Draw(&batch, 1);
    }

    if (liquidDecal) {
        GxRsSet(GxRs_PolygonOffset, 0.0f);
    }
}

// VERIFY: eebe62d2 manual
// OFFSET: 0x00820720
void CM2SceneRender::DrawBatchProj() {
    DebugLog("BatchProj: model=%s index=%d", this->m_curModel->m_shared->m_fileNameWithoutPath, this->m_curElement->m_index);

    M2Element* element = this->m_curElement;
    this->m_curBatch = element->m_batch;
    this->m_curSkinSection = element->m_skinSection;

    CAaBox box;
    box.b.x = 0.0f;
    box.b.y = 0.0f;
    box.b.z = 0.0f;
    box.t.x = 0.0f;
    box.t.y = 0.0f;
    box.t.z = 0.0f;
    this->m_curMaterial = &this->m_data->m_materials[this->m_curBatch->m_materialIndex];

    C44Matrix texMatrix;

    if (!this->m_curModel->GetRegionBounds(this->m_curSkinSection, box, texMatrix)) {
        return;
    }

    box.b.z = box.b.z - 2.0f;
    box.t.z = box.t.z + 2.0f;

    C44Matrix depthMatrix;
    depthMatrix.a0 = 0.0f;
    depthMatrix.a1 = 0.0f;
    depthMatrix.a2 = 0.0f;
    depthMatrix.a3 = 0.0f;
    depthMatrix.b0 = 0.0f;
    depthMatrix.b1 = 0.0f;
    depthMatrix.b2 = 0.0f;
    depthMatrix.b3 = 0.0f;
    depthMatrix.c1 = 0.0f;
    depthMatrix.c2 = 0.0f;
    depthMatrix.c3 = 0.0f;
    depthMatrix.d2 = 0.0f;
    depthMatrix.c0 = 1.0f / (box.t.z - box.b.z);
    depthMatrix.d0 = (this->m_scene->m_viewInv.d2 - box.b.z) * depthMatrix.c0;
    depthMatrix.d1 = 0.5f;
    depthMatrix.d3 = 1.0f;

    C3Vector color = this->m_curModel->m_diffuseColor;
    uint32_t colorIndex = this->m_curBatch->m_colorIndex;

    if (colorIndex < this->m_data->m_colors.m_count) {
        const C3Vector& modelColor = this->m_curModel->m_colors[colorIndex].m_colorTrack.m_currentValue;
        color.x = modelColor.x * color.x;
        color.y = modelColor.y * color.y;
        color.z = modelColor.z * color.z;
    }

    color.x = color.x + this->m_curModel->m_emissiveColor.x;
    color.y = color.y + this->m_curModel->m_emissiveColor.y;
    color.z = color.z + this->m_curModel->m_emissiveColor.z;

    CImVector imColor;
    imColor.r = static_cast<uint8_t>(static_cast<int32_t>((color.x >= 0.0f ? (color.x >= 1.0f ? 1.0f : color.x) : 0.0f) * 255.0f));
    imColor.g = static_cast<uint8_t>(static_cast<int32_t>((color.y >= 0.0f ? (color.y >= 1.0f ? 1.0f : color.y) : 0.0f) * 255.0f));
    imColor.b = static_cast<uint8_t>(static_cast<int32_t>((color.z >= 0.0f ? (color.z >= 1.0f ? 1.0f : color.z) : 0.0f) * 255.0f));

    float alpha = this->m_curElement->m_alpha;
    imColor.a = static_cast<uint8_t>(static_cast<int32_t>((alpha < 0.0f ? 0.0f : (alpha >= 1.0f ? 1.0f : alpha)) * 255.0f));

    this->SetupTextures();
    this->SetupLighting();
    this->SetupMaterial();

    // HoT: a one texture decal must not inherit the previous draw's second texture as its depth fade.
    if (this->m_curBatch->m_textureCount < 2) {
        g_theGxDevicePtr->RsSet(GxRs_Texture1, nullptr);
    }

    CShaderEffect* effect;

    if (g_theGxDevicePtr->m_appRenderStates[GxRs_BlendingMode].m_value.m_data.i[0] == GxBlend_Mod) {
        effect = this->m_curLocalLighting ? this->m_projectedModAddEffect : this->m_projectedModAddUnlitEffect;
    } else {
        effect = this->m_curLocalLighting ? this->m_projectedModModEffect : this->m_projectedModModUnlitEffect;
    }

    effect->SetCurrent();
    this->SetupBillboardView(*reinterpret_cast<const C3Vector*>(&this->m_scene->m_viewInv.d0));
    CShaderEffect::SetTexMtx_TexGen(GxTexGen_World, texMatrix, 0);
    CShaderEffect::SetTexMtx_TexGen(GxTexGen_World, depthMatrix, 1);
    this->m_scene->m_projectTextureCallback(box, imColor, this->m_curLocalLighting, this->m_scene->m_projectTextureParam, (this->m_curModel->m_fFlags >> 2) & 1);
    g_theGxDevicePtr->XformSetView(s_identity);

    CGxMatrixStack& world = g_theGxDevicePtr->m_xforms[GxXform_World];
    world.m_dirty = 1;
    world.m_flags[world.m_level] &= ~CGxMatrixStack::F_Identity;
    world.m_mtx[world.m_level] = s_identity;
}

// VERIFY: 2ff5e9df manual
// OFFSET: 0x00820AE0
void CM2SceneRender::DrawBatchDoodad(M2Element* elements, uint32_t* indices) {
    DebugLog("BatchDoodad: model=%s index=%d", this->m_curModel->m_shared->m_fileNameWithoutPath, this->m_curElement->m_index);

    M2Element* element = this->m_curElement;
    this->m_curBatch = element->m_batch;
    this->m_curSkinSection = element->m_skinSection;
    this->m_curMaterial = &this->m_data->m_materials[this->m_curBatch->m_materialIndex];
    element->m_effect->SetCurrent();

    this->SetupLighting();
    this->SetupMaterial();
    this->SetupTextures();

    uint32_t total = this->m_curElement->m_count;
    uint32_t instances = this->m_curShared->AllocInstances(total);

    if (instances > total) {
        instances = total;
    }

    this->m_curShared->SetIndices();

    CGxBatch batch;
    batch.m_primType = GxPrim_Triangles;
    batch.m_start = this->m_curSkinSection->m_indexStart;
    batch.m_count = 0;
    batch.m_minIndex = 0;
    batch.m_maxIndex = 0;

    if (CShaderEffect::s_enableShaders) {
        this->m_curShared->SetVertices(0);

        for (uint32_t done = 0; done < total; done += instances) {
            if (done + instances > total) {
                instances = total - done;
            }

            float* constants = g_theGxDevicePtr->ShaderConstantsLock(GxSh_Vertex) + 31 * 4;
            uint32_t registers = 0;

            for (uint32_t n = 0; n < instances; n++) {
                CM2Model* model = elements[indices[done + n]].m_model;

                for (uint32_t i = 0; i < this->m_curSkinSection->m_boneCount; i++) {
                    const C44Matrix& bone = model->m_boneMatrices[this->m_data->m_boneCombos[i + this->m_curSkinSection->m_boneComboIndex]];
                    constants[0] = bone.a0;
                    constants[1] = bone.b0;
                    constants[2] = bone.c0;
                    constants[3] = bone.d0;
                    constants[4] = bone.a1;
                    constants[5] = bone.b1;
                    constants[6] = bone.c1;
                    constants[7] = bone.d1;
                    constants[8] = bone.a2;
                    constants[9] = bone.b2;
                    constants[10] = bone.c2;
                    constants[11] = bone.d2;
                    constants += 12;
                    registers++;
                }
            }

            g_theGxDevicePtr->ShaderConstantsUnlock(GxSh_Vertex, 31, 3 * registers);
            CShaderEffect::SetShaders(this->m_curElement->m_vertexPermute, this->m_curElement->m_pixelPermute);

            batch.m_count = instances * this->m_curSkinSection->m_indexCount;
            batch.m_maxIndex = instances * this->m_curShared->m_skinData->m_vertices.m_count - 1;
            g_theGxDevicePtr->Draw(&batch, 1);
        }
    } else {
        for (uint32_t done = 0; done < total; done += instances) {
            if (done + instances > total) {
                instances = total - done;
            }

            CGxBuf* buf = g_theGxDevicePtr->BufStream(GxPoolTarget_Vertex, 32, instances * this->m_curSkinSection->m_vertexCount);
            uint8_t* vertices = reinterpret_cast<uint8_t*>(g_theGxDevicePtr->BufLock(buf));

            if (!vertices) {
                return;
            }

            M2SkinSection* section = this->m_curSkinSection;
            int32_t normalize = section->m_boneCount != 1;

            for (uint32_t n = 0; n < instances; n++) {
                CM2Model* model = elements[indices[done + n]].m_model;
                CM2Model::s_transformVertices[section->m_boneInfluences](model, section, vertices, 0);
                section = this->m_curSkinSection;
                vertices += 32 * section->m_vertexCount;

                if (!normalize) {
                    const C44Matrix& bone = model->m_boneMatrices[this->m_data->m_boneCombos[section->m_boneComboIndex]];
                    normalize = fabsf(bone.a2 * bone.a2 + bone.a1 * bone.a1 + bone.a0 * bone.a0 - 1.0f) > 0.001f;
                }
            }

            g_theGxDevicePtr->BufUnlock(buf, 0);
            buf->m_hasData = 1;
            GxPrimVertexPtr(buf, GxVBF_PNT);
            GxRsSet(GxRs_NormalizeNormals, normalize);

            batch.m_count = instances * this->m_curSkinSection->m_indexCount;
            batch.m_maxIndex = instances * this->m_curSkinSection->m_vertexCount - 1;
            g_theGxDevicePtr->Draw(&batch, 1);
        }
    }
}

// VERIFY: 96d74aec manual
// OFFSET: 0x00820F40
void CM2SceneRender::DrawRibbon() {
    HoT::Profiler::Scope profilerScope(HoT::Profiler::Zone::Ribbons);
    DebugLog("Ribbon: model=%s index=%d", this->m_curModel->m_shared->m_fileNameWithoutPath, this->m_curElement->m_index);

    this->m_curMaterial = &this->m_data->m_materials[this->m_data->m_ribbons[this->m_curElement->m_index].m_materialIndices[0]];
    this->m_particleUnlitEffect->SetCurrent();
    this->SetupTextures();
    this->SetupLighting();
    this->SetupMaterial();
    this->SetupBillboardView(C3Vector(0.0f, 0.0f, 0.0f));
    CShaderEffect::SetTexMtx_Identity(0);

    CRibbonEmitter* emitter = this->m_curModel->m_ribbonEmitters[this->m_curElement->m_index];

    // HoT: each layer of a modern ribbon takes its own texture transform.
    const HoT::Models::ModernRibbon* modern = emitter->m_layerCount > 1 ? HoT::Models::GetRibbon(this->m_curModel->m_shared->m_modern, this->m_curElement->m_index) : nullptr;

    if (modern) {
        for (uint32_t layer = 0; layer < emitter->m_layerCount; layer++) {
            uint16_t transform = modern->m_layerTransforms[layer];
            emitter->SetLayerTransform(layer, transform < this->m_data->m_textureTransforms.m_count ? &this->m_curModel->m_textureMatrices[transform] : nullptr);
        }
    }

    emitter->Render(static_cast<const C44Matrix*>(this->m_curModel->m_frameOfReference));
    g_theGxDevicePtr->XformSetView(s_identity);

    CGxMatrixStack& world = g_theGxDevicePtr->m_xforms[GxXform_World];
    world.m_dirty = 1;
    world.m_flags[world.m_level] &= ~CGxMatrixStack::F_Identity;
    world.m_mtx[world.m_level] = s_identity;
}

// VERIFY: 693b5e5e manual
// OFFSET: 0x00821040
void CM2SceneRender::RenderBatchedParticle(CParticleEmitter2* emitter, CGxBuf* buf, uint32_t instanceCount) {
    CShaderEffect* effect = (emitter->m_params.m_materialFlags & CParticleMat::LIT) ? this->m_particleEffect : this->m_particleUnlitEffect;

    g_theGxDevicePtr->RsSet(GxRs_Texture0, TextureGetGxTex(emitter->m_texture, 0, nullptr));
    GxRsSet(GxRs_Texture1, nullptr);
    effect->SetCurrent();
    this->SetupLighting();
    this->SetupMaterial();
    CParticleEmitter2::RenderParticleInstances(buf, instanceCount, emitter);
}

// VERIFY: 1504273d manual
// OFFSET: 0x00821100
uint32_t CM2SceneRender::DrawBatchedParticle(uint32_t index, M2Element* elements, uint32_t* indices, uint32_t count) {
    HoT::Profiler::Scope profilerScope(HoT::Profiler::Zone::Particles);
    uint32_t* first = &indices[index];
    M2Element* element = &elements[*first];
    CParticleEmitter2* emitter = element->m_emitter;
    uint32_t instanceSize = sizeof(CParticleEmitter2::ParticleInstance);
    uint32_t materialFlags = emitter->m_params.m_materialFlags;
    uint32_t materialBlend = emitter->m_params.m_materialBlend;
    CM2Lighting* lighting = element->m_model->m_currentLighting;
    uint32_t maxInstances = 0x100000 / instanceSize;
    CTexture* texture = emitter->m_texture;
    uint32_t particles = 0x4000 / emitter->m_vertsPerParticle;

    if (particles >= emitter->m_liveList.m_count) {
        particles = emitter->m_liveList.m_count;
    }

    uint32_t instances = particles * (emitter->m_vertsPerParticle / 4);
    uint32_t batched = 1;

    for (uint32_t i = index + 1; i < count; i++) {
        M2Element* other = &elements[indices[i]];

        if (other->m_type != M2_ELEMENT_PARTICLE) {
            break;
        }

        CParticleEmitter2* otherEmitter = other->m_emitter;
        uint32_t otherParticles = 0x4000 / otherEmitter->m_vertsPerParticle;

        if (otherParticles >= otherEmitter->m_liveList.m_count) {
            otherParticles = otherEmitter->m_liveList.m_count;
        }

        uint32_t otherInstances = otherParticles * (otherEmitter->m_vertsPerParticle / 4);

        if (otherEmitter->m_params.m_materialBlend != materialBlend) {
            break;
        }

        // HoT: modern emitters carry their own layers and multipliers, only the same source emitter shares a batch.
        if ((emitter->UsesModernShader() || otherEmitter->UsesModernShader()) && otherEmitter->m_modern != emitter->m_modern) {
            break;
        }

        uint32_t lit = otherEmitter->m_params.m_materialFlags & CParticleMat::LIT;

        if (lit != (materialFlags & CParticleMat::LIT) || ((otherEmitter->m_params.m_materialFlags ^ materialFlags) & CParticleMat::FOGGED) || ((otherEmitter->m_params.m_materialFlags ^ materialFlags) & CParticleMat::DEPTH_WRITE)) {
            break;
        }

        if ((reinterpret_cast<intptr_t>(otherEmitter->m_texture) - reinterpret_cast<intptr_t>(texture)) >> 2) {
            break;
        }

        if (otherInstances + instances > maxInstances) {
            break;
        }

        if (lit && !CM2SceneRender::LightingColorsMatch(other->m_model->m_currentLighting, lighting)) {
            break;
        }

        batched++;
        instances += otherInstances;
    }

    if (!instances) {
        return 0;
    }

    DebugLog("ParticleBatch");

    CGxMatrixStack& viewStack = g_theGxDevicePtr->m_xforms[GxXform_View];
    C44Matrix view = viewStack.m_mtx[viewStack.m_level];
    this->SetupBillboardView(*reinterpret_cast<const C3Vector*>(&this->m_scene->m_viewInv.d0));

    CGxBuf* buf = g_theGxDevicePtr->BufStream(GxPoolTarget_Vertex, instanceSize, instances);
    uint8_t* data = reinterpret_cast<uint8_t*>(g_theGxDevicePtr->BufLock(buf));
    uint32_t renderedInstances = 0;

    for (uint32_t i = 0; i < batched; i++) {
        emitter = elements[first[i]].m_emitter;
        emitter->Render(static_cast<const C44Matrix*>(this->m_curModel->m_frameOfReference), data, i == 0);
        uint32_t emitted = emitter->m_renderedParticles * (emitter->m_vertsPerParticle / 4);
        renderedInstances += emitted;
        data += instanceSize * emitted;
    }

    g_theGxDevicePtr->BufUnlock(buf, 0);
    buf->m_hasData = 1;

    if (renderedInstances) {
        this->RenderBatchedParticle(emitter, buf, renderedInstances);
    }

    g_theGxDevicePtr->XformSetView(view);

    return batched - 1;
}

// VERIFY: 8d8a4c2d manual
// OFFSET: 0x008214E0
uint32_t CM2SceneRender::DrawParticle(uint32_t index, M2Element* elements, uint32_t* indices, uint32_t count) {
    HoT::Profiler::Scope profilerScope(HoT::Profiler::Zone::Particles);
    CParticleEmitter2* emitter = this->m_curElement->m_emitter;
    uint32_t flags = emitter->m_params.m_materialFlags;
    M2Material material;
    material.m_flags = M2Material::TWO_SIDED;

    if (!(flags & CParticleMat::LIT)) {
        material.m_flags = M2Material::UNLIT_TWO_SIDED;
    }

    if (!(flags & CParticleMat::FOGGED)) {
        material.m_flags |= M2Material::UNFOGGED;
    }

    if (!(flags & CParticleMat::DEPTH_WRITE)) {
        material.m_flags |= M2Material::NO_DEPTH_WRITE;
    }

    material.m_blendMode = static_cast<M2BLEND>(ParticleBlendToM2Blend(emitter->m_params.m_materialBlend));

    this->m_curMaterial = &material;
    this->m_prevMaterial = nullptr;

    if (this->m_cache->m_flags & CM2Cache::CACHE_BATCH_PARTICLES) {
        return this->DrawBatchedParticle(index, elements, indices, count);
    }

    CGxTex* gxTex = TextureGetGxTex(emitter->m_texture, 0, nullptr);

    if (!gxTex) {
        return 0;
    }

    DebugLog("Particle: model=%s", this->m_curModel->m_shared->m_fileNameWithoutPath);

    CShaderEffect* effect = (emitter->m_params.m_materialFlags & CParticleMat::LIT) ? this->m_particleEffect : this->m_particleUnlitEffect;
    g_theGxDevicePtr->RsSet(GxRs_Texture0, gxTex);
    GxRsSet(GxRs_Texture1, nullptr);
    effect->SetCurrent();
    this->SetupLighting();
    this->SetupMaterial();
    this->SetupBillboardView(*reinterpret_cast<const C3Vector*>(&this->m_scene->m_viewInv.d0));
    emitter->Render(static_cast<const C44Matrix*>(this->m_curModel->m_frameOfReference), nullptr, 1);
    g_theGxDevicePtr->XformSetView(s_identity);

    CGxMatrixStack& world = g_theGxDevicePtr->m_xforms[GxXform_World];
    world.m_dirty = 1;
    world.m_flags[world.m_level] &= ~CGxMatrixStack::F_Identity;
    world.m_mtx[world.m_level] = s_identity;

    return 0;
}

// VERIFY: fdd10672 auto
// OFFSET: 0x00823070
void CM2SceneRender::BeginFixed(const C3Vector& position) {
    this->SetupTextures();
    this->SetupLighting();
    this->SetupMaterial();
    g_theGxDevicePtr->RsSet(GxRs_VertexShader, nullptr);
    g_theGxDevicePtr->RsSet(GxRs_PixelShader, nullptr);
    this->SetupBillboardView(position);
    g_theGxDevicePtr->RsPush();
}

// VERIFY: 10b5aef5 auto
// OFFSET: 0x008230D0
void CM2SceneRender::DrawCallback() {
    DebugLog("Callback");

    this->BeginFixed(C3Vector(0.0f, 0.0f, 0.0f));
    this->m_curModel->m_drawCallback(this->m_curModel, this->m_curModel->m_currentLighting, this->m_curModel->m_drawArg);
    CM2SceneRender::EndFixed();
    CShaderEffect::UpdateProjMatrix();
}

static std::atomic<uint32_t> s_particlePrebuildNext;

static void ParticlePrebuildThread(void* param) {
    uint32_t count = CParticleEmitter2::PrebuildCount();

    for (uint32_t i = s_particlePrebuildNext.fetch_add(1); i < count; i = s_particlePrebuildNext.fetch_add(1)) {
        CParticleEmitter2::PrebuildRun(i);
    }
}

// VERIFY: ae7d8da4 manual
// OFFSET: 0x00823130
void CM2SceneRender::Draw(M2PASS pass, M2Element* elements, uint32_t* indices, uint32_t count) {
    if (!count) {
        return;
    }

    // FIX: forget the previous pass, its state was popped by RsPop so no batch may skip setting it
    this->m_prevElement = nullptr;
    this->m_prevType = -1;
    this->m_prevModel = nullptr;
    this->m_prevShared = nullptr;
    this->m_prevLighting = nullptr;
    this->m_prevLocalLighting = 0;
    this->m_prevFogMode = 0xFFFFFFFF;
    this->m_prevBatch = nullptr;
    this->m_prevSkinSection = nullptr;
    this->m_prevMaterial = nullptr;

    // FIX: the pass's particle vertices are built on the animation workers before drawing starts
    CParticleEmitter2::PrebuildClear();

    if (this->m_cache->m_flags & 4) {
        HoT::Profiler::Scope prebuildScope(HoT::Profiler::Zone::ParticlePrebuild);
        C44Matrix billboardView = this->m_scene->m_view;
        billboardView.Translate(*reinterpret_cast<const C3Vector*>(&this->m_scene->m_viewInv.d0));
        uint32_t particles = 0;

        for (uint32_t i = 0; i < count; i++) {
            M2Element* element = &elements[indices[i]];

            if (element->m_type == 4) {
                particles += element->m_emitter->PrebuildAdd(static_cast<const C44Matrix*>(element->m_model->m_frameOfReference), billboardView);
            }
        }

        if (particles >= 256) {
            s_particlePrebuildNext.store(0);
            this->m_cache->RunThreads(&ParticlePrebuildThread, nullptr);
        } else {
            CParticleEmitter2::PrebuildClear();
        }
    }

    g_theGxDevicePtr->RsPush();

    CGxMatrixStack& viewStack = g_theGxDevicePtr->m_xforms[GxXform_View];
    C44Matrix view = viewStack.m_mtx[viewStack.m_level];

    for (uint32_t xf = GxXform_Tex0; xf <= GxXform_World; xf++) {
        g_theGxDevicePtr->XformPush(static_cast<EGxXform>(xf));
    }

    g_theGxDevicePtr->XformSetView(s_identity);

    CGxMatrixStack& world = g_theGxDevicePtr->m_xforms[GxXform_World];
    world.m_dirty = 1;
    world.m_flags[world.m_level] &= ~CGxMatrixStack::F_Identity;
    world.m_mtx[world.m_level] = s_identity;

    GxRsSet(GxRs_DepthFunc, GxCmp_LEqual);
    GxRsSet(GxRs_PolygonOffset, 0);
    GxRsSet(GxRs_Lighting, 0);
    GxRsSet(GxRs_Fog, 0);
    GxRsSet(GxRs_MatSpecularExp, 0.0f);

    if (CShaderEffect::s_enableShaders) {
        C44Matrix projection = g_theGxDevicePtr->m_projNative;

        if (g_theGxDevicePtr->DeviceApi() == GxApi_OpenGl) {
            projection.c0 = projection.c0 * -1.0f;
            projection.c1 = projection.c1 * -1.0f;
            projection.c2 = projection.c2 * -1.0f;
            projection.c3 = -1.0f * projection.c3;
        }

        this->m_matrix = projection.Inverse(projection.Determinant());
        this->m_matrix = this->m_matrix.Transpose();
        CShaderEffect::UpdateProjMatrix();
        CShadowCache::SetShadowMapGenericGlobal();
    }

    this->m_pass = pass;
    HoT::Profiler::Count(HoT::Profiler::Counter::M2Elements, count);

    for (uint32_t i = 0; i < count; i++) {
        M2Element* element = &elements[indices[i]];

        if (element->m_type != M2_ELEMENT_DOODAD_BATCH && (element->m_model->m_fFlags & M2_CULLED) && element->m_type != M2_ELEMENT_PARTICLE) {
            continue;
        }

        this->m_curElement = element;
        this->m_curType = element->m_type;
        this->m_curModel = element->m_model;
        this->m_curShared = this->m_curModel->m_shared;
        this->m_curLocalLighting = 1;
        this->m_curFogMode = FOG_LIGHTING_COLOR;
        this->m_curBatch = nullptr;
        this->m_curSkinSection = nullptr;
        this->m_curLighting = this->m_curModel->m_currentLighting;
        this->m_curMaterial = &this->m_defaultMaterial;
        this->m_data = this->m_curShared->m_data;
        this->m_cache->LinkToSharedUpdateList(this->m_curShared);
        HoT::Profiler::ModelScope modelScope(this->m_curModel);

        switch (this->m_curElement->m_type) {
            case M2_ELEMENT_BATCH:
                this->DrawBatch();
                break;
            case M2_ELEMENT_PROJECTED_BATCH:
                this->DrawBatchProj();
                break;
            case M2_ELEMENT_DOODAD_BATCH:
                this->DrawBatchDoodad(elements, &indices[i]);
                i += this->m_curElement->m_count - 1;
                break;
            case M2_ELEMENT_RIBBON:
                this->DrawRibbon();
                break;
            case M2_ELEMENT_PARTICLE:
                i += this->DrawParticle(i, elements, indices, count);
                break;
            case M2_ELEMENT_CALLBACK:
                this->DrawCallback();
                break;
            default:
                continue;
        }

        this->m_prevElement = this->m_curElement;
        this->m_prevType = this->m_curType;
        this->m_prevModel = this->m_curModel;
        this->m_prevShared = this->m_curShared;
        // FIX: the original copied prev into cur, so the lighting early-out in SetupLighting never hit
        this->m_prevLighting = this->m_curLighting;
        this->m_prevLocalLighting = this->m_curLocalLighting;
        this->m_prevFogMode = this->m_curFogMode;
        this->m_prevBatch = this->m_curBatch;
        this->m_prevSkinSection = this->m_curSkinSection;
        this->m_prevMaterial = this->m_curMaterial;
    }

    for (uint32_t xf = GxXform_Tex0; xf <= GxXform_World; xf++) {
        CGxMatrixStack& stack = g_theGxDevicePtr->m_xforms[xf];

        if (stack.m_level) {
            stack.m_level--;
        }

        stack.m_dirty = 1;
    }

    g_theGxDevicePtr->XformSetView(view);
    g_theGxDevicePtr->RsPop();
    GxRsSet(GxRs_Fog, 0);
    CParticleEmitter2::PrebuildClear();
}
