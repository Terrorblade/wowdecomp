#ifndef ENGINE_SOURCE_GX_CGXDEVICED3D_SCENEDEPTH_H
#define ENGINE_SOURCE_GX_CGXDEVICED3D_SCENEDEPTH_H

#include <windows.h>
#include <d3d9.h>

// HoT: the window depth buffer as an INTZ texture, so retail liquids can read the scene depth behind them.
// Shared by CGxDeviceD3d and CGxDeviceD3d9Ex. Multisampled windows keep the stock depth buffer, INTZ cannot be multisampled.
namespace GxD3dSceneDepth {

struct State {
    IDirect3DTexture9* m_texture = nullptr;
    IDirect3DPixelShader9* m_copyShader = nullptr;
};

// Swaps depthSurface, the window depth buffer just fetched after a create or reset, for an INTZ texture of the same size.
void Create(State& state, IDirect3D9* d3d, IDirect3DDevice9* device, D3DFORMAT adapterFormat, LPDIRECT3DSURFACE9& depthSurface);

// Drops the texture before a reset. The surface the device holds in place of its depth buffer is released by the caller.
void Release(State& state);

// Draws the INTZ depth into dest, a render target texture of the window's size. The device state is restored afterwards.
bool Copy(State& state, IDirect3DDevice9* device, IDirect3DTexture9* dest);

}

#endif
