#include "Engine/Source/Gx/CGxDeviceD3d/SceneDepth.h"
#include "Engine/Source/Gx/CGxDeviceD3d/SceneDepthShaderCode.h"

namespace GxD3dSceneDepth {

static const D3DFORMAT FORMAT_INTZ = static_cast<D3DFORMAT>(MAKEFOURCC('I', 'N', 'T', 'Z'));

struct CopyVertex {
    float m_x;
    float m_y;
    float m_z;
    float m_rhw;
    float m_u;
    float m_v;
};

void Create(State& state, IDirect3D9* d3d, IDirect3DDevice9* device, D3DFORMAT adapterFormat, LPDIRECT3DSURFACE9& depthSurface) {
    Release(state);

    if (!d3d || !device || !depthSurface) {
        return;
    }

    D3DSURFACE_DESC desc;

    if (FAILED(depthSurface->GetDesc(&desc)) || desc.MultiSampleType != D3DMULTISAMPLE_NONE) {
        return;
    }

    if (FAILED(d3d->CheckDeviceFormat(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, adapterFormat, D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_TEXTURE, FORMAT_INTZ))) {
        return;
    }

    IDirect3DTexture9* texture = nullptr;

    if (FAILED(device->CreateTexture(desc.Width, desc.Height, 1, D3DUSAGE_DEPTHSTENCIL, FORMAT_INTZ, D3DPOOL_DEFAULT, &texture, nullptr)) || !texture) {
        return;
    }

    IDirect3DSurface9* surface = nullptr;

    if (FAILED(texture->GetSurfaceLevel(0, &surface)) || !surface) {
        texture->Release();
        return;
    }

    depthSurface->Release();
    depthSurface = surface;
    state.m_texture = texture;

    device->SetDepthStencilSurface(surface);
    device->Clear(0, nullptr, D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0, 1.0f, 0);
}

void Release(State& state) {
    if (state.m_texture) {
        state.m_texture->Release();
        state.m_texture = nullptr;
    }

    if (state.m_copyShader) {
        state.m_copyShader->Release();
        state.m_copyShader = nullptr;
    }
}

bool Copy(State& state, IDirect3DDevice9* device, IDirect3DTexture9* dest) {
    if (!state.m_texture || !device || !dest) {
        return false;
    }

    if (!state.m_copyShader && FAILED(device->CreatePixelShader(reinterpret_cast<const DWORD*>(SceneDepthShaderCode::s_sceneDepthCopyPixel), &state.m_copyShader))) {
        state.m_copyShader = nullptr;
        return false;
    }

    IDirect3DSurface9* destSurface = nullptr;

    if (FAILED(dest->GetSurfaceLevel(0, &destSurface)) || !destSurface) {
        return false;
    }

    D3DSURFACE_DESC destDesc;
    D3DSURFACE_DESC depthDesc;

    if (FAILED(destSurface->GetDesc(&destDesc)) || FAILED(state.m_texture->GetLevelDesc(0, &depthDesc)) || destDesc.Width != depthDesc.Width || destDesc.Height != depthDesc.Height) {
        destSurface->Release();
        return false;
    }

    IDirect3DStateBlock9* saved = nullptr;

    if (FAILED(device->CreateStateBlock(D3DSBT_ALL, &saved)) || !saved) {
        destSurface->Release();
        return false;
    }

    IDirect3DSurface9* savedColor = nullptr;
    IDirect3DSurface9* savedDepth = nullptr;
    device->GetRenderTarget(0, &savedColor);
    device->GetDepthStencilSurface(&savedDepth);

    // The INTZ texture cannot be sampled while it is the depth buffer, so the copy draws without one.
    device->SetRenderTarget(0, destSurface);
    device->SetDepthStencilSurface(nullptr);

    device->SetVertexShader(nullptr);
    device->SetPixelShader(state.m_copyShader);
    device->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
    device->SetTexture(0, state.m_texture);
    device->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
    device->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
    device->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    device->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    device->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    device->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);
    device->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
    device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    device->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    device->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    device->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    device->SetRenderState(D3DRS_FOGENABLE, FALSE);
    device->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
    device->SetRenderState(D3DRS_CLIPPLANEENABLE, 0);

    float width = static_cast<float>(destDesc.Width);
    float height = static_cast<float>(destDesc.Height);
    const CopyVertex quad[4] = {
        { -0.5f, -0.5f, 0.0f, 1.0f, 0.0f, 0.0f },
        { width - 0.5f, -0.5f, 0.0f, 1.0f, 1.0f, 0.0f },
        { -0.5f, height - 0.5f, 0.0f, 1.0f, 0.0f, 1.0f },
        { width - 0.5f, height - 0.5f, 0.0f, 1.0f, 1.0f, 1.0f },
    };

    bool drawn = SUCCEEDED(device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(CopyVertex)));

    device->SetTexture(0, nullptr);
    device->SetRenderTarget(0, savedColor);
    device->SetDepthStencilSurface(savedDepth);
    saved->Apply();
    saved->Release();

    if (savedColor) {
        savedColor->Release();
    }

    if (savedDepth) {
        savedDepth->Release();
    }

    destSurface->Release();
    return drawn;
}

}
