#include <cmath>
#include <cstdint>
#include <cstring>
#include <malloc.h>
#include <new>
#include "Engine/Source/Gx/CGxDeviceD3d9Ex/CGxDeviceD3d9Ex.h"
#include "HoT/Profiler/Profiler.h"
#include "HoT/Runtime/LuaRuntime.h"
#include "Engine/Source/Gx/Blit.h"
#include "Engine/Source/Gx/CGxBuf.h"
#include "Engine/Source/Gx/CGxPool.h"
#include "Engine/Source/Gx/CGxTex.h"
#include "Engine/Source/Gx/Gx.h"
#include "Engine/Source/Os/Error.h"
#include "Engine/Source/Os/TimeManager.h"
#include "Engine/Source/Os/Win64/OsMonitor.h"
#include "Engine/Source/Storm/H/storm.h"
#include "ThirdParty/nvapi/nvapi.h"
#include "Engine/Source/ShaderEffect/Types.h"
#include "GameVersion.h"

typedef IDirect3D9* (WINAPI* Direct3DCreate9Proc)(UINT sdkVersion);
typedef HRESULT (WINAPI* Direct3DCreate9ExProc)(UINT sdkVersion, IDirect3D9Ex** d3d);

// STATIC: 0x00A2F3E8
const D3DFORMAT CGxDeviceD3d9Ex::s_GxFormatToD3dFormat[CGxFormat::Formats_Last] = { D3DFMT_R5G6B5, D3DFMT_X8R8G8B8, D3DFMT_A8R8G8B8, D3DFMT_A2R10G10B10, D3DFMT_D16, D3DFMT_D24X8, D3DFMT_D24S8, D3DFMT_D32 };

// STATIC: 0x00A2F408
const uint32_t CGxDeviceD3d9Ex::s_gxAttribToD3dAttribSize[GxVertexAttribTypes_Last] = { 4, 4, 4, 8, 12, 4, 4 };

// STATIC: 0x00A2F424
static const D3DQUERYTYPE s_d3dQueryTypes[1] = { D3DQUERYTYPE_OCCLUSION };

// STATIC: 0x00A2FA98
const D3DCUBEMAP_FACES CGxDeviceD3d9Ex::s_faceTypes[GxTexCubeFaces_Last] = { D3DCUBEMAP_FACE_POSITIVE_X, D3DCUBEMAP_FACE_NEGATIVE_X, D3DCUBEMAP_FACE_POSITIVE_Y, D3DCUBEMAP_FACE_NEGATIVE_Y, D3DCUBEMAP_FACE_POSITIVE_Z, D3DCUBEMAP_FACE_NEGATIVE_Z };

// STATIC: 0x00A2FA64
const D3DFORMAT CGxDeviceD3d9Ex::s_GxTexFmtToD3dFmt[GxTexFormats_Last] = { D3DFMT_UNKNOWN, D3DFMT_A8B8G8R8, D3DFMT_A8R8G8B8, D3DFMT_A4R4G4B4, D3DFMT_A1R5G5B5, D3DFMT_R5G6B5, D3DFMT_DXT1, D3DFMT_DXT3, D3DFMT_DXT5, D3DFMT_V8U8, D3DFMT_G16R16F, D3DFMT_R32F, D3DFMT_D24X8 };

// STATIC: 0x00A2FAD8
const D3DPRIMITIVETYPE CGxDeviceD3d9Ex::s_primitiveConversion[GxPrims_Last] = { D3DPT_POINTLIST, D3DPT_LINELIST, D3DPT_LINESTRIP, D3DPT_TRIANGLELIST, D3DPT_TRIANGLESTRIP, D3DPT_TRIANGLEFAN };

// STATIC: 0x00A2FAF0
const D3DDECLUSAGE CGxDeviceD3d9Ex::s_gxAttribToD3dAttribUsage[GxVAs_Last] = { D3DDECLUSAGE_POSITION, D3DDECLUSAGE_BLENDWEIGHT, D3DDECLUSAGE_BLENDINDICES, D3DDECLUSAGE_NORMAL, D3DDECLUSAGE_COLOR, D3DDECLUSAGE_COLOR, D3DDECLUSAGE_TEXCOORD, D3DDECLUSAGE_TEXCOORD, D3DDECLUSAGE_TEXCOORD, D3DDECLUSAGE_TEXCOORD, D3DDECLUSAGE_TEXCOORD, D3DDECLUSAGE_TEXCOORD, D3DDECLUSAGE_TEXCOORD, D3DDECLUSAGE_TEXCOORD };

// STATIC: 0x00A2FB28
const uint32_t CGxDeviceD3d9Ex::s_gxAttribToD3dAttribUsageIndex[GxVAs_Last] = { 0, 0, 0, 0, 0, 1, 0, 1, 2, 3, 4, 5, 6, 7 };

// STATIC: 0x00A2FB68
const D3DBLEND CGxDeviceD3d9Ex::s_srcBlend[GxBlends_Last] = { D3DBLEND_ONE, D3DBLEND_ONE, D3DBLEND_SRCALPHA, D3DBLEND_SRCALPHA, D3DBLEND_DESTCOLOR, D3DBLEND_DESTCOLOR, D3DBLEND_DESTCOLOR, D3DBLEND_INVSRCALPHA, D3DBLEND_INVSRCALPHA, D3DBLEND_SRCALPHA, D3DBLEND_ONE, D3DBLEND_BLENDFACTOR, D3DBLEND_INVDESTCOLOR, D3DBLEND_ONE };

// STATIC: 0x00A2FB98
const D3DBLEND CGxDeviceD3d9Ex::s_dstBlend[GxBlends_Last] = { D3DBLEND_ZERO, D3DBLEND_ZERO, D3DBLEND_INVSRCALPHA, D3DBLEND_ONE, D3DBLEND_ZERO, D3DBLEND_SRCCOLOR, D3DBLEND_ONE, D3DBLEND_ONE, D3DBLEND_ZERO, D3DBLEND_ZERO, D3DBLEND_ONE, D3DBLEND_INVBLENDFACTOR, D3DBLEND_ONE, D3DBLEND_INVSRCALPHA };

// STATIC: 0x00A2FBC8
const D3DTEXTUREADDRESS CGxDeviceD3d9Ex::s_wrapModes[2] = { D3DTADDRESS_CLAMP, D3DTADDRESS_WRAP };

// STATIC: 0x00A2FBD0
static const D3DTEXTUREOP s_texOp[GxTexOps_Last] = { D3DTOP_MODULATE, D3DTOP_MODULATE2X, D3DTOP_ADD, D3DTOP_SELECTARG2, D3DTOP_BLENDCURRENTALPHA, D3DTOP_BLENDDIFFUSEALPHA };

// STATIC: 0x00A2FBE8
static const uint32_t s_texArgs[GxTexOps_Last][2] = { { D3DTA_TEXTURE, D3DTA_CURRENT }, { D3DTA_TEXTURE, D3DTA_CURRENT }, { D3DTA_TEXTURE, D3DTA_CURRENT }, { D3DTA_TEXTURE, D3DTA_CURRENT }, { D3DTA_CURRENT, D3DTA_TEXTURE }, { D3DTA_TEXTURE, D3DTA_CURRENT } };

// STATIC: 0x00A2FC18
const D3DCMPFUNC CGxDeviceD3d9Ex::s_cmpFunc[GxCmps_Last] = { D3DCMP_LESSEQUAL, D3DCMP_EQUAL, D3DCMP_GREATEREQUAL, D3DCMP_LESS };

// STATIC: 0x00A2FC28
const D3DCULL CGxDeviceD3d9Ex::s_cullMode[3] = { D3DCULL_NONE, D3DCULL_CW, D3DCULL_CCW };

// STATIC: 0x00AD8F8C
EGxTexFormat CGxDeviceD3d9Ex::s_GxTexFormatToUse[GxTexFormats_Last] = { GxTex_Unknown, GxTex_Abgr8888, GxTex_Argb8888, GxTex_Argb4444, GxTex_Argb1555, GxTex_Rgb565, GxTex_Dxt1, GxTex_Dxt3, GxTex_Dxt5, GxTex_Uv88, GxTex_Gr1616F, GxTex_R32F, GxTex_D24X8 };

// STATIC: 0x00AD8FC0
D3DDECLTYPE CGxDeviceD3d9Ex::s_gxAttribToD3dAttribType[GxVertexAttribTypes_Last] = { D3DDECLTYPE_D3DCOLOR, D3DDECLTYPE_UBYTE4, D3DDECLTYPE_UBYTE4N, D3DDECLTYPE_FLOAT2, D3DDECLTYPE_FLOAT3, D3DDECLTYPE_SHORT2, D3DDECLTYPE_FLOAT1 };

// STATIC: 0x00AD8FE0
D3DTEXTUREFILTERTYPE CGxDeviceD3d9Ex::s_filterModes[GxTexFilters_Last][3] = { { D3DTEXF_POINT, D3DTEXF_POINT, D3DTEXF_NONE }, { D3DTEXF_LINEAR, D3DTEXF_LINEAR, D3DTEXF_NONE }, { D3DTEXF_POINT, D3DTEXF_POINT, D3DTEXF_POINT }, { D3DTEXF_LINEAR, D3DTEXF_LINEAR, D3DTEXF_POINT }, { D3DTEXF_LINEAR, D3DTEXF_LINEAR, D3DTEXF_LINEAR }, { D3DTEXF_LINEAR, D3DTEXF_LINEAR, D3DTEXF_LINEAR } };

// STATIC: 0x00AD9028
static uint32_t s_normalizeNormals = 5;

// STATIC: 0x00C60694
static LPDIRECT3DSURFACE9 s_savedDepthSurface;

// STATIC: 0x00C60778
static D3DMATERIAL9 s_d3dMaterial;

// STATIC: 0x00C607C0
static D3DLIGHT9 s_d3dLight;

// STATIC: 0x00C60828
static int32_t s_isIdent;

// VERIFY: b5b93d3e manual
// OFFSET: 0x0068FA60
void CGxDeviceD3d9Ex::IBufUnlock(CGxBuf* buf) {
    CGxPool* pool = buf->m_pool;
    EmergencyMem& emergencyMem = this->m_emergencyMem[pool->m_target];

    if (emergencyMem.m_lock) {
        emergencyMem.Unlock();
        buf->m_valid = 0;
        this->m_intF5C = 1;
        return;
    }

    HRESULT result = S_OK;

    switch (pool->m_target) {
        case GxPoolTarget_Vertex:
            result = static_cast<LPDIRECT3DVERTEXBUFFER9>(pool->m_apiSpecific)->Unlock();
            break;

        case GxPoolTarget_Index:
            result = static_cast<LPDIRECT3DINDEXBUFFER9>(pool->m_apiSpecific)->Unlock();
            break;

        default:
            break;
    }

    buf->m_valid = SUCCEEDED(result);
}

// VERIFY: 00ed1a7a auto
// OFFSET: 0x0068FAE0
int32_t CGxDeviceD3d9Ex::BufUnlock(CGxBuf* buf, uint32_t size) {
    CGxDevice::BufUnlock(buf, size);
    this->IBufUnlock(buf);

    return 1;
}

// VERIFY: 054f73c7 manual
// OFFSET: 0x0068FB10
char* CGxDeviceD3d9Ex::IBufLock(CGxBuf* buf) {
    HoT::Profiler::Count(HoT::Profiler::Counter::BufLocks);
    HoT::Profiler::Count(HoT::Profiler::Counter::BufLockBytes, buf->m_size);
    CGxPool* pool = buf->m_pool;

    if (!this->m_context) {
        return static_cast<char*>(this->m_emergencyMem[pool->m_target].Lock(buf->m_size));
    }

    DWORD flags = 0;

    if (pool->m_usage == GxPoolUsage_Stream) {
        uint32_t index = (buf->m_itemSize + pool->m_offset - 1) - (buf->m_itemSize + pool->m_offset - 1) % buf->m_itemSize;

        if (index + buf->m_size > static_cast<uint32_t>(pool->m_size)) {
            flags = D3DLOCK_DISCARD;
            HoT::Profiler::Count(HoT::Profiler::Counter::BufDiscards);
            pool->Discard();
            buf->m_index = 0;
            pool->m_offset = buf->m_size;
        } else {
            flags = D3DLOCK_NOOVERWRITE;
            buf->m_index = index;
            pool->m_offset = index + buf->m_size;
        }
    } else if (pool->m_usage == GxPoolUsage_Dynamic) {
        flags = D3DLOCK_NOOVERWRITE;
    }

    char* data = nullptr;

    if (!pool->m_apiSpecific) {
        this->CreatePoolAPI(pool);
    }

    if (!pool->m_apiSpecific) {
        return static_cast<char*>(this->m_emergencyMem[pool->m_target].Lock(buf->m_size));
    }

    HRESULT result = S_OK;

    switch (pool->m_target) {
        case GxPoolTarget_Vertex:
            result = static_cast<LPDIRECT3DVERTEXBUFFER9>(pool->m_apiSpecific)->Lock(buf->m_index, buf->m_size, reinterpret_cast<void**>(&data), flags);
            break;

        case GxPoolTarget_Index:
            result = static_cast<LPDIRECT3DINDEXBUFFER9>(pool->m_apiSpecific)->Lock(buf->m_index, buf->m_size, reinterpret_cast<void**>(&data), flags);
            break;

        default:
            break;
    }

    if (SUCCEEDED(result) && buf->m_size) {
        __try {
            volatile char* probe = data;

            if (pool->m_usage == GxPoolUsage_Stream) {
                *probe = 0;
            } else {
                *probe = *probe;
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            result = E_FAIL;
        }
    }

    if (FAILED(result)) {
        this->IBufUnlock(buf);
        return static_cast<char*>(this->m_emergencyMem[pool->m_target].Lock(buf->m_size));
    }

    return data;
}

// VERIFY: 496b202a auto
// OFFSET: 0x0068FCE0
char* CGxDeviceD3d9Ex::BufLock(CGxBuf* buf) {
    HoT::Profiler::Scope profilerScope(HoT::Profiler::Zone::BufLock);
    CGxDevice::BufLock(buf);

    return this->IBufLock(buf);
}

// VERIFY: a5f01490 auto
// OFFSET: 0x0068FD00
void CGxDeviceD3d9Ex::BufData(CGxBuf* buf, const void* data, uint32_t size, uint32_t offset) {
    CGxDevice::BufData(buf, data, size, offset);

    char* dst = this->IBufLock(buf);
    memcpy(dst + offset, data, size);
    this->IBufUnlock(buf);
}

// VERIFY: bc454786 auto
// OFFSET: 0x0068E140
void CGxDeviceD3d9Ex::IUnloadD3dLib(HINSTANCE& d3dLib, LPDIRECT3D9& d3d) {
    if (d3d) {
        d3d->Release();
        d3d = nullptr;
    }

    if (d3dLib) {
        FreeLibrary(d3dLib);
        d3dLib = nullptr;
    }
}

// VERIFY: 01b7ea49 manual
// OFFSET: 0x0068E180
LPDIRECT3DINDEXBUFFER9 CGxDeviceD3d9Ex::ICreateD3dIB(EGxPoolUsage usage, uint32_t size, int32_t wide) {
    D3DPOOL d3dPool = this->m_d3dDeviceEx ? D3DPOOL_DEFAULT : D3DPOOL_MANAGED;
    DWORD d3dUsage = D3DUSAGE_WRITEONLY | (this->m_d3dIsHwDevice ? 0 : D3DUSAGE_SOFTWAREPROCESSING);

    if (usage == GxPoolUsage_Stream || usage == GxPoolUsage_Dynamic) {
        d3dUsage |= D3DUSAGE_DYNAMIC;
        d3dPool = D3DPOOL_DEFAULT;
    }

    LPDIRECT3DINDEXBUFFER9 indexBuffer = nullptr;
    // HoT: a pool hinted Index32 holds 32-bit indices.
    HRESULT hr = this->m_d3dDevice->CreateIndexBuffer(size, d3dUsage, wide ? D3DFMT_INDEX32 : D3DFMT_INDEX16, d3dPool, &indexBuffer, nullptr);

    return SUCCEEDED(hr) ? indexBuffer : nullptr;
}

// VERIFY: 82c6d0a0 auto
// OFFSET: 0x0068E1F0
void CGxDeviceD3d9Ex::IReleaseD3dPool(CGxPool* pool) {
    if (pool->m_usage == GxPoolUsage_Stream) {
        pool->m_offset = 0;
    }

    pool->Invalidate();

    if (pool->m_apiSpecific) {
        switch (pool->m_target) {
            case GxPoolTarget_Vertex:
                static_cast<LPDIRECT3DVERTEXBUFFER9>(pool->m_apiSpecific)->Release();
                break;

            case GxPoolTarget_Index:
                static_cast<LPDIRECT3DINDEXBUFFER9>(pool->m_apiSpecific)->Release();
                break;

            default:
                break;
        }

        pool->m_apiSpecific = nullptr;
    }
}

// VERIFY: b8d9aff3 manual
// OFFSET: 0x0069FDC0
void CGxDeviceD3d9Ex::DeviceEvictResources() {
    if (!this->m_context || !this->m_d3dDevice) {
        return;
    }

    HRESULT hr = this->m_d3dDevice->EvictManagedResources();

    if (FAILED(hr) && hr == D3DERR_DRIVERINTERNALERROR) {
        SErrDisplayError(STORM_ERROR_FATAL_CONDITION, __FILE__, __LINE__, "Driver internal error on EvictManagedResources().", 0, 1, 0x11111111);
    }
}

// VERIFY: 8b1a78da auto
// OFFSET: 0x0068E4C0
void CGxDeviceD3d9Ex::DeviceSetGamma(float gamma) {
    CGxDevice::DeviceSetGamma(gamma);

    if ((this->m_d3dCaps.Caps2 & D3DCAPS2_FULLSCREENGAMMA) && !this->IDevIsWindowed()) {
        this->m_d3dDevice->SetGammaRamp(0, D3DSGR_NO_CALIBRATION, reinterpret_cast<const D3DGAMMARAMP*>(&this->m_gammaRamp));
    }
}

// VERIFY: 26ddf6a2 auto
// OFFSET: 0x0068E720
void CGxDeviceD3d9Ex::PoolDestroy(CGxPool* pool) {
    if (pool) {
        this->IReleaseD3dPool(pool);
        CGxDevice::PoolDestroy(pool);
    }
}

// VERIFY: 92c29e35 auto
// OFFSET: 0x0068E750
void CGxDeviceD3d9Ex::CursorSetVisible(int32_t visible) {
    CGxDevice::CursorSetVisible(visible);

    if (this->m_hwCursor && this->m_context) {
        POINT point;
        GetCursorPos(&point);
        ScreenToClient(this->m_hwnd, &point);

        RECT rect;
        GetClientRect(this->m_hwnd, &rect);

        if (point.x >= rect.left && point.x < rect.right && point.y >= rect.top && point.y < rect.bottom) {
            this->m_d3dDevice->ShowCursor(this->m_cursorVisible);
        }
    }
}

// VERIFY: b563a954 auto
// OFFSET: 0x0068E7E0
void CGxDeviceD3d9Ex::CursorUnlock(uint32_t x, uint32_t y) {
    CGxDevice::CursorUnlock(x, y);
    this->m_hwCursorDirty = 1;
}

// VERIFY: 5981a386 auto
// OFFSET: 0x0069FFD0
void CGxDeviceD3d9Ex::ICursorDraw() {
    if (!this->m_hwCursor) {
        this->ISceneBegin();
    }

    CGxDevice::ICursorDraw();

    if (!this->m_hwCursor) {
        this->ISceneEnd();
    }

    if (!this->m_hwCursor || !this->m_hwCursorDirty || !this->m_hwCursorBitmap || !this->m_context) {
        return;
    }

    D3DLOCKED_RECT lockedRect;
    if (SUCCEEDED(this->m_hwCursorBitmap->LockRect(&lockedRect, nullptr, 0))) {
        for (uint32_t y = 0; y < 32; y++) {
            memcpy(static_cast<uint8_t*>(lockedRect.pBits) + y * lockedRect.Pitch, &this->m_cursor[y * 32], 32 * sizeof(uint32_t));
        }

        this->m_hwCursorBitmap->UnlockRect();
        this->m_d3dDevice->SetCursorProperties(this->m_cursorHotspotX, this->m_cursorHotspotY, this->m_hwCursorBitmap);
    }

    this->m_hwCursorDirty = 0;
}

// VERIFY: b0b8ffac auto
// OFFSET: 0x0068E900
void CGxDeviceD3d9Ex::ICursorCreate(const CGxFormat& format) {
    CGxDevice::ICursorCreate(format);

    if (this->m_hwCursor && !this->m_hwCursorTexture && !this->m_hwCursorBitmap) {
        if (this->m_d3dDeviceEx) {
            this->m_d3dDevice->CreateOffscreenPlainSurface(32, 32, D3DFMT_A8R8G8B8, D3DPOOL_SCRATCH, &this->m_hwCursorBitmap, nullptr);
        } else {
            this->m_d3dDevice->CreateTexture(32, 32, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &this->m_hwCursorTexture, nullptr);

            if (this->m_hwCursorTexture) {
                this->m_hwCursorTexture->GetSurfaceLevel(0, &this->m_hwCursorBitmap);
            }
        }

        this->m_hwCursorDirty = 1;
        this->ICursorDraw();
    }
}

// VERIFY: 5e459f5f auto
// OFFSET: 0x0068E980
void CGxDeviceD3d9Ex::StereoSetConvergence(float convergence) {
    this->m_d3dStereoDirty = 1;
    this->m_d3dStereoConvergence = convergence;
}

// VERIFY: 1956001f auto
// OFFSET: 0x0068E9A0
void CGxDeviceD3d9Ex::StereoSetSeparation(float separation) {
    this->m_d3dStereoDirty = 1;
    this->m_d3dStereoSeparation = separation;
}

// VERIFY: 78ca7245 auto
// OFFSET: 0x006A0140
void CGxDeviceD3d9Ex::QueryCreate(CGxQuery*& query, EGxQueryType type) {
    CGxDevice::QueryCreate(query, type);

    CGxQuery* gxQuery = query;
    LPDIRECT3DQUERY9 d3dQuery;

    if (!gxQuery->m_apiSpecific && this->m_d3dDevice->CreateQuery(s_d3dQueryTypes[gxQuery->m_type], &d3dQuery) == D3D_OK) {
        gxQuery->m_apiSpecific = d3dQuery;
    }
}

// VERIFY: 99d91da3 auto
// OFFSET: 0x006A01C0
bool CGxDeviceD3d9Ex::QueryBegin(CGxQuery* query) {
    if (!this->m_context) {
        return false;
    }

    LPDIRECT3DQUERY9 d3dQuery;

    if (!query->m_apiSpecific) {
        if (this->m_d3dDevice->CreateQuery(s_d3dQueryTypes[query->m_type], &d3dQuery) == D3D_OK) {
            query->m_apiSpecific = d3dQuery;
        }

        if (!query->m_apiSpecific) {
            return false;
        }
    }

    HRESULT hr = D3D_OK;

    if (query->m_type == GxQueryType_Occlusion) {
        hr = static_cast<LPDIRECT3DQUERY9>(query->m_apiSpecific)->Issue(D3DISSUE_BEGIN);
    }

    return hr == D3D_OK;
}

// VERIFY: 39b1f656 auto
// OFFSET: 0x006A0280
bool CGxDeviceD3d9Ex::QueryGetParam(CGxQuery* query, EGxQueryParam param, uint32_t& data) {
    if (!this->m_context) {
        return false;
    }

    LPDIRECT3DQUERY9 d3dQuery;

    if (!query->m_apiSpecific) {
        if (this->m_d3dDevice->CreateQuery(s_d3dQueryTypes[query->m_type], &d3dQuery) == D3D_OK) {
            query->m_apiSpecific = d3dQuery;
        }

        if (!query->m_apiSpecific) {
            return false;
        }
    }

    switch (param) {
        case GxQueryParam_DataSize:
            data = static_cast<LPDIRECT3DQUERY9>(query->m_apiSpecific)->GetDataSize();
            return true;

        case GxQueryParam_ResultAvailable:
            data = static_cast<LPDIRECT3DQUERY9>(query->m_apiSpecific)->GetData(nullptr, 0, 0) == D3D_OK;
            return false;

        default:
            return false;
    }
}

// VERIFY: 1721b50d manual
// OFFSET: 0x006A0AA0
int32_t CGxDeviceD3d9Ex::ILoadD3dLib(HINSTANCE& d3dLib, LPDIRECT3D9& d3d) {
    IDirect3D9Ex* d3dEx;
    return CGxDeviceD3d9Ex::ILoadD3dLib(d3dLib, d3d, d3dEx);
}

int32_t CGxDeviceD3d9Ex::ILoadD3dLib(HINSTANCE& d3dLib, LPDIRECT3D9& d3d, IDirect3D9Ex*& d3dEx) {
    d3dLib = nullptr;
    d3d = nullptr;
    d3dEx = nullptr;
    d3dLib = LoadLibraryA("d3d9.dll");

    if (d3dLib) {
        Direct3DCreate9ExProc d3dCreateExProc = reinterpret_cast<Direct3DCreate9ExProc>(GetProcAddress(d3dLib, "Direct3DCreate9Ex"));

        if (d3dCreateExProc && SUCCEEDED(d3dCreateExProc(D3D_SDK_VERSION, &d3dEx)) && d3dEx) {
            d3d = d3dEx;
            return 1;
        }

        d3dEx = nullptr;

        Direct3DCreate9Proc d3dCreateProc = reinterpret_cast<Direct3DCreate9Proc>(GetProcAddress(d3dLib, "Direct3DCreate9"));

        if (d3dCreateProc) {
            d3d = d3dCreateProc(D3D_SDK_VERSION);

            if (d3d) {
                return 1;
            }

            CGxDevice::Log("CGxDeviceD3d9Ex::ILoadD3dLib(): unable to d3dCreateProc()");
        } else {
            CGxDevice::Log("CGxDeviceD3d9Ex::ILoadD3dLib(): unable to GetProcAddress()");
        }
    } else {
        CGxDevice::Log("CGxDeviceD3d9Ex::ILoadD3dLib(): unable to LoadLibrary()");
    }

    CGxDeviceD3d9Ex::IUnloadD3dLib(d3dLib, d3d);

    return 0;
}

// VERIFY: f9ef6a1f auto
// OFFSET: 0x0069FE10
void CGxDeviceD3d9Ex::ISetWindowFocus(int32_t focus) {
    this->m_windowFocus = focus;

    if (focus) {
        this->m_hwCursorDirty = 1;

        if (!this->m_format.m_window) {
            RECT rect;
            GetWindowRect(this->m_hwnd, &rect);
            ClipCursor(&rect);
        }
    }
}

// VERIFY: 19cbc2ae manual
// OFFSET: 0x0069FB00
LPDIRECT3DVERTEXBUFFER9 CGxDeviceD3d9Ex::ICreateD3dVB(EGxPoolUsage usage, uint32_t size) {
    D3DPOOL d3dPool = this->m_d3dDeviceEx ? D3DPOOL_DEFAULT : D3DPOOL_MANAGED;
    DWORD d3dUsage = D3DUSAGE_WRITEONLY | (this->m_d3dIsHwDevice ? 0 : D3DUSAGE_SOFTWAREPROCESSING);

    if (usage == GxPoolUsage_Stream || usage == GxPoolUsage_Dynamic) {
        d3dUsage |= D3DUSAGE_DYNAMIC;
        d3dPool = D3DPOOL_DEFAULT;
    }

    LPDIRECT3DVERTEXBUFFER9 vertexBuffer = nullptr;
    HRESULT hr = this->m_d3dDevice->CreateVertexBuffer(size, d3dUsage, 0, d3dPool, &vertexBuffer, nullptr);

    return SUCCEEDED(hr) ? vertexBuffer : nullptr;
}

// VERIFY: 3adc423a auto
// OFFSET: 0x0069FB70
int32_t CGxDeviceD3d9Ex::CreatePoolAPI(CGxPool* pool) {
    HoT::Profiler::Scope profilerScope(HoT::Profiler::Zone::BufPoolCreate);

    switch (pool->m_target) {
        case GxPoolTarget_Vertex:
            pool->m_apiSpecific = this->ICreateD3dVB(pool->m_usage, pool->m_size);
            break;

        case GxPoolTarget_Index:
            pool->m_apiSpecific = this->ICreateD3dIB(pool->m_usage, pool->m_size, (pool->m_hint & GxPoolHintBit_Index32) != 0);
            break;

        default:
            break;
    }

    return 1;
}

// VERIFY: dbb70169 auto
// OFFSET: 0x0069FE80
void CGxDeviceD3d9Ex::DeviceSetGamma(const CGxGammaRamp& ramp) {
    CGxDevice::DeviceSetGamma(ramp);

    if ((this->m_d3dCaps.Caps2 & D3DCAPS2_FULLSCREENGAMMA) && !this->IDevIsWindowed()) {
        this->m_d3dDevice->SetGammaRamp(0, D3DSGR_NO_CALIBRATION, reinterpret_cast<const D3DGAMMARAMP*>(&this->m_gammaRamp));
    }
}

// VERIFY: 22db4c70 auto
// OFFSET: 0x0069FED0
void* CGxDeviceD3d9Ex::DeviceWindow() {
    return this->m_hwnd;
}

// VERIFY: 3aec10de manual
// OFFSET: 0x0069FF40
void CGxDeviceD3d9Ex::DeviceOverride(EGxOverride override, uint32_t value) {
    CGxDevice::DeviceOverride(override, value);

    if (override == GxOverride_PixelShader) {
        this->m_caps.m_shaderTargets[GxSh_Pixel] = value;
    } else if (override == GxOverride_TexNonPow2) {
        this->m_caps.m_texNonPow2 = value != 0;
    }
}

// VERIFY: 8201a77c auto
// OFFSET: 0x0069FF80
void CGxDeviceD3d9Ex::PoolSizeSet(CGxPool* pool, uint32_t size) {
    HoT::Profiler::Count(HoT::Profiler::Counter::PoolResizes);
    this->IReleaseD3dPool(pool);
    pool->m_size = size;

    switch (pool->m_target) {
        case GxPoolTarget_Vertex:
            pool->m_apiSpecific = this->ICreateD3dVB(pool->m_usage, size);
            break;

        case GxPoolTarget_Index:
            pool->m_apiSpecific = this->ICreateD3dIB(pool->m_usage, size, (pool->m_hint & GxPoolHintBit_Index32) != 0);
            break;

        default:
            break;
    }
}

// VERIFY: 3db8ada4 auto
// OFFSET: 0x006A00C0
void CGxDeviceD3d9Ex::ICursorDestroy() {
    CGxDevice::ICursorDestroy();

    if (this->m_hwCursorBitmap) {
        this->m_hwCursorBitmap->Release();
        this->m_hwCursorBitmap = nullptr;
    }

    if (this->m_hwCursorTexture) {
        this->m_hwCursorTexture->Release();
        this->m_hwCursorTexture = nullptr;
    }
}

// VERIFY: 906c2790 auto
// OFFSET: 0x006A0110
float CGxDeviceD3d9Ex::StereoGetConvergence() {
    return this->m_d3dStereoConvergence;
}

// VERIFY: 3a189593 auto
// OFFSET: 0x006A0120
float CGxDeviceD3d9Ex::StereoGetSeparation() {
    return this->m_d3dStereoSeparation;
}

// VERIFY: 1ec1b584 auto
// OFFSET: 0x006A0130
bool CGxDeviceD3d9Ex::StereoEnabled() {
    return this->m_d3dStereoEnabled == 1;
}

// VERIFY: 2eb719d9 auto
// OFFSET: 0x006A0190
void CGxDeviceD3d9Ex::QueryDestroy(CGxQuery*& query) {
    CGxQuery* gxQuery = query;

    if (gxQuery->m_apiSpecific) {
        static_cast<LPDIRECT3DQUERY9>(gxQuery->m_apiSpecific)->Release();
    }

    gxQuery->m_apiSpecific = nullptr;
    CGxDevice::QueryDestroy(query);
}

// VERIFY: 765a7f05 auto
// OFFSET: 0x006A0240
bool CGxDeviceD3d9Ex::QueryEnd(CGxQuery* query) {
    if (!this->m_context || !query->m_apiSpecific) {
        return false;
    }

    HRESULT hr = D3D_OK;

    if (query->m_type == GxQueryType_Occlusion) {
        hr = static_cast<LPDIRECT3DQUERY9>(query->m_apiSpecific)->Issue(D3DISSUE_END);
    }

    return hr == D3D_OK;
}

// VERIFY: da78fb94 manual
// OFFSET: 0x006A0310
bool CGxDeviceD3d9Ex::QueryGetData(CGxQuery* query, uint32_t& data) {
    if (!this->m_context || !query->m_apiSpecific) {
        return false;
    }

    LPDIRECT3DQUERY9 d3dQuery = static_cast<LPDIRECT3DQUERY9>(query->m_apiSpecific);
    HRESULT hr;

    do {
        hr = d3dQuery->GetData(&data, d3dQuery->GetDataSize(), D3DGETDATA_FLUSH);
    } while (hr == S_FALSE);

    return hr == D3D_OK;
}

// VERIFY: f32e894f manual
// OFFSET: 0x006A7540
void CGxDeviceD3d9Ex::ISceneEnd() {
    if (!this->m_inScene) {
        return;
    }

    this->m_d3dDevice->EndScene();
    this->m_inScene = 0;

    if (this->m_texCacheUsed <= this->m_texCacheSize) {
        return;
    }

    CGxTex* next;

    for (CGxTex* texId = this->m_texDestroyList.Head(); !this->m_texDestroyList.IsEnd(texId); texId = next) {
        next = this->m_texDestroyList.RawNext(texId);

        if (this->m_texCacheUsed < this->m_texCacheSize) {
            break;
        }

        this->ITexReleaseD3dTexture(texId);
        CGxDevice::TexDestroy(texId);
    }

    for (CGxTex* texId = this->m_texCacheList.Head(); !this->m_texCacheList.IsEnd(texId); texId = next) {
        next = this->m_texCacheList.RawNext(texId);

        if (this->m_texCacheUsed < this->m_texCacheSize) {
            break;
        }

        this->ITexReleaseD3dTexture(texId);
    }
}

// VERIFY: a8ee8b66 auto
// OFFSET: 0x006A5A00
void CGxDeviceD3d9Ex::CapsWindowSize(CRect& rect) {
    rect = this->DeviceCurWindow();
}

// VERIFY: 1cd998c2 manual
// OFFSET: 0x006A5E10
void CGxDeviceD3d9Ex::IShaderCreate(CGxShader* shader) {
    if (shader->m_target == GxSh_Vertex) {
        this->IShaderCreateVertex(shader);
    } else if (shader->m_target == GxSh_Pixel) {
        this->IShaderCreatePixel(shader);
    }
}

// VERIFY: 9c6771d8 auto
// OFFSET: 0x006A9920
void CGxDeviceD3d9Ex::CapsWindowSizeInScreenCoords(CRect& rect) {
    if (this->IDevIsWindowed()) {
        const CRect& window = this->DeviceCurWindow();
        POINT points[2];
        points[0].x = 0;
        points[0].y = 0;
        points[1].x = static_cast<LONG>(window.maxX);
        points[1].y = static_cast<LONG>(window.maxY);
        MapWindowPoints(this->m_hwnd, nullptr, points, 2);
        rect.minY = static_cast<float>(points[0].y);
        rect.minX = static_cast<float>(points[0].x);
        rect.maxY = static_cast<float>(points[1].y);
        rect.maxX = static_cast<float>(points[1].x);
    } else {
        rect = this->DeviceCurWindow();
    }
}

// VERIFY: a6e9c218 manual
// OFFSET: 0x006A9B40
void CGxDeviceD3d9Ex::XformSetProjection(const C44Matrix& matrix) {
    CGxDevice::XformSetProjection(matrix);

    C44Matrix projNative = matrix;

    if (!(fabs(projNative.c3 - 1.0f) < 0.00000023841858f) && !(fabs(projNative.c3) < 0.00000023841858f)) {
        projNative *= 1.0f / projNative.c3;
    }

    if (projNative.d3 == 0.0f) {
        float minZ = -(projNative.d2 / (projNative.c2 + 1.0f));
        float maxZ = -(projNative.d2 / (projNative.c2 - 1.0f));
        projNative.c2 = maxZ / (maxZ - minZ);
        projNative.d2 = maxZ * minZ / (minZ - maxZ);
    } else {
        float invC2 = 1.0f / projNative.c2;
        float minZ = (-1.0f - projNative.d2) * invC2;
        float maxZ = (1.0f - projNative.d2) * invC2;
        projNative.c2 = 1.0f / (maxZ - minZ);
        projNative.d2 = minZ / (minZ - maxZ);
    }

    if (!(this->m_appMasterEnables & (1 << GxMasterEnable_NormalProjection)) && projNative.d3 != 1.0f) {
        C44Matrix scale;
        scale.a0 = 0.2f;
        scale.b1 = 0.2f;
        scale.c2 = 0.2f;
        projNative = projNative * scale;
    }

    this->m_xforms[GxXform_Projection].m_dirty = 1;
    this->m_projNative = projNative;
}

// VERIFY: 6d54d3f9 auto
// OFFSET: 0x006A9E00
void CGxDeviceD3d9Ex::XformSetView(const C44Matrix& matrix) {
    CGxDevice::XformSetView(matrix);
}

// VERIFY: ad3f6a3b auto
// OFFSET: 0x006AA070
void CGxDeviceD3d9Ex::IShaderCreatePixel(CGxShader* shader) {
    HoT::Profiler::Scope profilerScope(HoT::Profiler::Zone::ShaderCreate);
    HoT::Profiler::Count(HoT::Profiler::Counter::ShaderCreates);
    shader->m_valid = 0;

    if (!this->m_context) {
        return;
    }

    shader->m_loaded = 1;

    LPDIRECT3DPIXELSHADER9 pixelShader;

    if (shader->m_code.Count() && this->m_d3dDevice->CreatePixelShader(reinterpret_cast<const DWORD*>(shader->m_code.m_data), &pixelShader) == D3D_OK) {
        shader->m_apiSpecific = pixelShader;
        shader->m_valid = 1;
    }
}

// VERIFY: d17e64b7 auto
// OFFSET: 0x006AA0D0
void CGxDeviceD3d9Ex::IShaderCreateVertex(CGxShader* shader) {
    HoT::Profiler::Scope profilerScope(HoT::Profiler::Zone::ShaderCreate);
    HoT::Profiler::Count(HoT::Profiler::Counter::ShaderCreates);
    shader->m_valid = 0;

    if (!this->m_context) {
        return;
    }

    shader->m_loaded = 1;

    LPDIRECT3DVERTEXSHADER9 vertexShader;

    if (shader->m_code.Count() && this->m_d3dDevice->CreateVertexShader(reinterpret_cast<const DWORD*>(shader->m_code.m_data), &vertexShader) == D3D_OK) {
        shader->m_apiSpecific = vertexShader;
        shader->m_valid = 1;
    }
}

// VERIFY: 984b0baf manual
// OFFSET: 0x006AA130
void CGxDeviceD3d9Ex::ShaderCreate(CGxShader** shaders, EGxShTarget target, const char* path, const char* name, uint32_t permutations) {
    CGxDevice::ShaderCreate(shaders, target, path, name, permutations);

    if (permutations == 1 && !shaders[0]->m_loaded) {
        if (target == GxSh_Vertex) {
            this->IShaderCreateVertex(shaders[0]);
        } else if (target == GxSh_Pixel) {
            this->IShaderCreatePixel(shaders[0]);
        }
    }
}

// VERIFY: 36525210 manual
// OFFSET: 0x006AA190
void CGxDeviceD3d9Ex::ShaderDestroy(CGxShader*& shader) {
    if (shader->m_target == GxSh_Vertex) {
        if (shader->m_refCount == 1) {
            if (shader->m_apiSpecific) {
                static_cast<LPDIRECT3DVERTEXSHADER9>(shader->m_apiSpecific)->Release();
                shader->m_apiSpecific = nullptr;
            }

            shader->m_loaded = 0;
        }
    } else if (shader->m_target == GxSh_Pixel) {
        if (shader->m_refCount == 1) {
            if (shader->m_apiSpecific) {
                static_cast<LPDIRECT3DPIXELSHADER9>(shader->m_apiSpecific)->Release();
                shader->m_apiSpecific = nullptr;
            }

            shader->m_loaded = 0;
        }
    }

    CGxDevice::ShaderDestroy(shader);
}

void CGxDeviceD3d9Ex::DeviceUnk81(uint32_t a, uint32_t b) {
}

void CGxDeviceD3d9Ex::DeviceUnk82() {
}

void CGxDeviceD3d9Ex::DeviceUnk83(uint32_t a, uint32_t b) {
}

// VERIFY: f8ff0fdc manual
// OFFSET: 0x006A3720
bool CGxDeviceD3d9Ex::GxVertexDecl::Compare(const D3DVERTEXELEMENT9* elements, uint32_t count) {
    if (count != this->m_count) {
        return false;
    }

    for (uint32_t i = 0; i < this->m_count; i++) {
        if (memcmp(&this->m_elements[i], &elements[i], sizeof(D3DVERTEXELEMENT9))) {
            return false;
        }
    }

    return true;
}

// VERIFY: b9411162 auto
// OFFSET: 0x006A3810
void CGxDeviceD3d9Ex::IStateSyncEnables() {
    if (this->m_appMasterEnables == this->m_hwMasterEnables) {
        return;
    }

    int32_t enable;

    if (this->NeedsUpdate(this->m_appMasterEnables, this->m_hwMasterEnables, 0, 0, GxMasterEnable_PolygonFill, enable)) {
        this->m_d3dDevice->SetRenderState(D3DRS_FILLMODE, enable ? D3DFILL_SOLID : D3DFILL_WIREFRAME);
    }

    this->m_hwMasterEnables = this->m_appMasterEnables;
}

// VERIFY: 4a1025da auto
// OFFSET: 0x006A3870
void CGxDeviceD3d9Ex::IStateSyncClipPlanes() {
    if (!this->m_clipPlaneMask) {
        return;
    }

    for (uint32_t i = 0; i < 6; i++) {
        if (this->m_clipPlaneMask & (1 << i)) {
            this->m_d3dDevice->SetClipPlane(i, reinterpret_cast<const float*>(&this->m_clipPlane[i]));
        }
    }

    this->m_clipPlaneMask = 0;
}

// VERIFY: 85a23fc4 manual
// OFFSET: 0x006A38D0
void CGxDeviceD3d9Ex::IStateSyncScissorRect() {
    if (!this->m_scissorRectDirty) {
        return;
    }

    const CRect& window = this->DeviceCurWindow();
    RECT rect;

    rect.left = static_cast<LONG>(this->m_scissorRect.minX * window.maxX + 0.5f);
    rect.right = static_cast<LONG>(this->m_scissorRect.maxX * window.maxX + 1.0f);

    if (this->m_textureTarget[0].m_apiSpecific || this->m_textureTarget[1].m_apiSpecific) {
        rect.top = static_cast<LONG>(this->m_scissorRect.minY * window.maxY + 0.5f);
        rect.bottom = static_cast<LONG>(1.0f + this->m_scissorRect.maxY * window.maxY);
    } else {
        rect.top = static_cast<LONG>((1.0f - this->m_scissorRect.maxY) * window.maxY + 0.5f);
        rect.bottom = static_cast<LONG>(1.0f + (1.0f - this->m_scissorRect.minY) * window.maxY);
    }

    if (rect.left < 0) {
        rect.left = 0;
    }

    if (rect.top < 0) {
        rect.top = 0;
    }

    if (rect.right > window.maxX) {
        rect.right = static_cast<LONG>(window.maxX);
    }

    if (rect.bottom > window.maxY) {
        rect.bottom = static_cast<LONG>(window.maxY);
    }

    this->m_d3dDevice->SetScissorRect(&rect);
    this->m_scissorRectDirty = 0;
}

// VERIFY: 982ac480 auto
// OFFSET: 0x006A78C0
void CGxDeviceD3d9Ex::ISetVertexBuffer(uint32_t stream, LPDIRECT3DVERTEXBUFFER9 buffer, uint32_t offset, uint32_t stride, int32_t keepOffset) {
    if (!this->m_caps.m_streamOffset && !keepOffset) {
        offset = 0;
    }

    if (this->m_d3dVertexStreamBuf[stream] != buffer || this->m_d3dVertexStreamOfs[stream] != offset || this->m_d3dVertexStreamStride[stream] != stride) {
        this->m_d3dDevice->SetStreamSource(stream, buffer, offset, stride);
        this->m_d3dVertexStreamBuf[stream] = buffer;
        this->m_d3dVertexStreamOfs[stream] = offset;
        this->m_d3dVertexStreamStride[stream] = stride;
    }
}

// VERIFY: 08119186 auto
// OFFSET: 0x006A7BE0
void CGxDeviceD3d9Ex::DsSet(EDeviceState state, uint32_t value) {
    if (this->m_deviceStates[state] == value) {
        return;
    }

    switch (state) {
        case Ds_SrcBlend:
            this->m_d3dDevice->SetRenderState(D3DRS_SRCBLEND, value);
            break;

        case Ds_DstBlend:
            this->m_d3dDevice->SetRenderState(D3DRS_DESTBLEND, value);
            break;

        case Ds_TssMagFilter0:
        case Ds_TssMagFilter1:
        case Ds_TssMagFilter2:
        case Ds_TssMagFilter3:
        case Ds_TssMagFilter4:
        case Ds_TssMagFilter5:
        case Ds_TssMagFilter6:
        case Ds_TssMagFilter7:
        case Ds_TssMagFilter8:
        case Ds_TssMagFilter9:
        case Ds_TssMagFilter10:
        case Ds_TssMagFilter11:
        case Ds_TssMagFilter12:
        case Ds_TssMagFilter13:
        case Ds_TssMagFilter14:
        case Ds_TssMagFilter15:
            this->m_d3dDevice->SetSamplerState(state - Ds_TssMagFilter0, D3DSAMP_MAGFILTER, value);
            break;

        case Ds_TssMinFilter0:
        case Ds_TssMinFilter1:
        case Ds_TssMinFilter2:
        case Ds_TssMinFilter3:
        case Ds_TssMinFilter4:
        case Ds_TssMinFilter5:
        case Ds_TssMinFilter6:
        case Ds_TssMinFilter7:
        case Ds_TssMinFilter8:
        case Ds_TssMinFilter9:
        case Ds_TssMinFilter10:
        case Ds_TssMinFilter11:
        case Ds_TssMinFilter12:
        case Ds_TssMinFilter13:
        case Ds_TssMinFilter14:
        case Ds_TssMinFilter15:
            this->m_d3dDevice->SetSamplerState(state - Ds_TssMinFilter0, D3DSAMP_MINFILTER, value);
            break;

        case Ds_TssMipFilter0:
        case Ds_TssMipFilter1:
        case Ds_TssMipFilter2:
        case Ds_TssMipFilter3:
        case Ds_TssMipFilter4:
        case Ds_TssMipFilter5:
        case Ds_TssMipFilter6:
        case Ds_TssMipFilter7:
        case Ds_TssMipFilter8:
        case Ds_TssMipFilter9:
        case Ds_TssMipFilter10:
        case Ds_TssMipFilter11:
        case Ds_TssMipFilter12:
        case Ds_TssMipFilter13:
        case Ds_TssMipFilter14:
        case Ds_TssMipFilter15:
            this->m_d3dDevice->SetSamplerState(state - Ds_TssMipFilter0, D3DSAMP_MIPFILTER, value);
            break;

        case Ds_TssWrapU0:
        case Ds_TssWrapU1:
        case Ds_TssWrapU2:
        case Ds_TssWrapU3:
        case Ds_TssWrapU4:
        case Ds_TssWrapU5:
        case Ds_TssWrapU6:
        case Ds_TssWrapU7:
        case Ds_TssWrapU8:
        case Ds_TssWrapU9:
        case Ds_TssWrapU10:
        case Ds_TssWrapU11:
        case Ds_TssWrapU12:
        case Ds_TssWrapU13:
        case Ds_TssWrapU14:
        case Ds_TssWrapU15:
            this->m_d3dDevice->SetSamplerState(state - Ds_TssWrapU0, D3DSAMP_ADDRESSU, value);
            break;

        case Ds_TssWrapV0:
        case Ds_TssWrapV1:
        case Ds_TssWrapV2:
        case Ds_TssWrapV3:
        case Ds_TssWrapV4:
        case Ds_TssWrapV5:
        case Ds_TssWrapV6:
        case Ds_TssWrapV7:
        case Ds_TssWrapV8:
        case Ds_TssWrapV9:
        case Ds_TssWrapV10:
        case Ds_TssWrapV11:
        case Ds_TssWrapV12:
        case Ds_TssWrapV13:
        case Ds_TssWrapV14:
        case Ds_TssWrapV15:
            this->m_d3dDevice->SetSamplerState(state - Ds_TssWrapV0, D3DSAMP_ADDRESSV, value);
            break;

        case Ds_TssTexTransformFlags0:
        case Ds_TssTexTransformFlags1:
        case Ds_TssTexTransformFlags2:
        case Ds_TssTexTransformFlags3:
        case Ds_TssTexTransformFlags4:
        case Ds_TssTexTransformFlags5:
        case Ds_TssTexTransformFlags6:
        case Ds_TssTexTransformFlags7:
            this->m_d3dDevice->SetTextureStageState(state - Ds_TssTexTransformFlags0, D3DTSS_TEXTURETRANSFORMFLAGS, value);
            break;

        case Ds_TssMaxAnisotropy0:
        case Ds_TssMaxAnisotropy1:
        case Ds_TssMaxAnisotropy2:
        case Ds_TssMaxAnisotropy3:
        case Ds_TssMaxAnisotropy4:
        case Ds_TssMaxAnisotropy5:
        case Ds_TssMaxAnisotropy6:
        case Ds_TssMaxAnisotropy7:
        case Ds_TssMaxAnisotropy8:
        case Ds_TssMaxAnisotropy9:
        case Ds_TssMaxAnisotropy10:
        case Ds_TssMaxAnisotropy11:
        case Ds_TssMaxAnisotropy12:
        case Ds_TssMaxAnisotropy13:
        case Ds_TssMaxAnisotropy14:
        case Ds_TssMaxAnisotropy15:
            this->m_d3dDevice->SetSamplerState(state - Ds_TssMaxAnisotropy0, D3DSAMP_MAXANISOTROPY, value);
            break;

        case Ds_TssTexCoordIndex0:
        case Ds_TssTexCoordIndex1:
        case Ds_TssTexCoordIndex2:
        case Ds_TssTexCoordIndex3:
        case Ds_TssTexCoordIndex4:
        case Ds_TssTexCoordIndex5:
        case Ds_TssTexCoordIndex6:
        case Ds_TssTexCoordIndex7:
            this->m_d3dDevice->SetTextureStageState(state - Ds_TssTexCoordIndex0, D3DTSS_TEXCOORDINDEX, value);
            break;

        case Ds_TssColorOp0:
        case Ds_TssColorOp1:
        case Ds_TssColorOp2:
        case Ds_TssColorOp3:
        case Ds_TssColorOp4:
        case Ds_TssColorOp5:
        case Ds_TssColorOp6:
        case Ds_TssColorOp7:
            this->m_d3dDevice->SetTextureStageState(state - Ds_TssColorOp0, D3DTSS_COLOROP, value);
            break;

        case Ds_TssAlphaOp0:
        case Ds_TssAlphaOp1:
        case Ds_TssAlphaOp2:
        case Ds_TssAlphaOp3:
        case Ds_TssAlphaOp4:
        case Ds_TssAlphaOp5:
        case Ds_TssAlphaOp6:
        case Ds_TssAlphaOp7:
            this->m_d3dDevice->SetTextureStageState(state - Ds_TssAlphaOp0, D3DTSS_ALPHAOP, value);
            break;

        case Ds_TssColorArg10:
        case Ds_TssColorArg11:
        case Ds_TssColorArg12:
        case Ds_TssColorArg13:
        case Ds_TssColorArg14:
        case Ds_TssColorArg15:
        case Ds_TssColorArg16:
        case Ds_TssColorArg17:
            this->m_d3dDevice->SetTextureStageState(state - Ds_TssColorArg10, D3DTSS_COLORARG1, value);
            break;

        case Ds_TssColorArg20:
        case Ds_TssColorArg21:
        case Ds_TssColorArg22:
        case Ds_TssColorArg23:
        case Ds_TssColorArg24:
        case Ds_TssColorArg25:
        case Ds_TssColorArg26:
        case Ds_TssColorArg27:
            this->m_d3dDevice->SetTextureStageState(state - Ds_TssColorArg20, D3DTSS_COLORARG2, value);
            break;

        case Ds_TssAlphaArg10:
        case Ds_TssAlphaArg11:
        case Ds_TssAlphaArg12:
        case Ds_TssAlphaArg13:
        case Ds_TssAlphaArg14:
        case Ds_TssAlphaArg15:
        case Ds_TssAlphaArg16:
        case Ds_TssAlphaArg17:
            this->m_d3dDevice->SetTextureStageState(state - Ds_TssAlphaArg10, D3DTSS_ALPHAARG1, value);
            break;

        case Ds_TssAlphaArg20:
        case Ds_TssAlphaArg21:
        case Ds_TssAlphaArg22:
        case Ds_TssAlphaArg23:
        case Ds_TssAlphaArg24:
        case Ds_TssAlphaArg25:
        case Ds_TssAlphaArg26:
        case Ds_TssAlphaArg27:
            this->m_d3dDevice->SetTextureStageState(state - Ds_TssAlphaArg20, D3DTSS_ALPHAARG2, value);
            break;

        case Ds_AmbientMaterialSource:
            this->m_d3dDevice->SetRenderState(D3DRS_AMBIENTMATERIALSOURCE, value);
            break;

        case Ds_DiffuseMaterialSource:
            this->m_d3dDevice->SetRenderState(D3DRS_DIFFUSEMATERIALSOURCE, value);
            break;

        case Ds_SpecularMaterialSource:
            this->m_d3dDevice->SetRenderState(D3DRS_SPECULARMATERIALSOURCE, value);
            break;

        case Ds_EmissiveMaterialSource:
            this->m_d3dDevice->SetRenderState(D3DRS_EMISSIVEMATERIALSOURCE, value);
            break;

        case Ds_Ambient:
            this->m_d3dDevice->SetRenderState(D3DRS_AMBIENT, value);
            break;

        case Ds_AlphaBlendEnable:
            this->m_d3dDevice->SetRenderState(D3DRS_ALPHABLENDENABLE, value);
            break;

        case Ds_AlphaTestEnable:
            this->m_d3dDevice->SetRenderState(D3DRS_ALPHATESTENABLE, value);
            break;

        case Ds_AlphaRef:
            this->m_d3dDevice->SetRenderState(D3DRS_ALPHAREF, value);
            break;

        case Ds_FogEnable:
            this->m_d3dDevice->SetRenderState(D3DRS_FOGENABLE, value);
            break;

        case Ds_ZWriteEnable:
            this->m_d3dDevice->SetRenderState(D3DRS_ZWRITEENABLE, value);
            break;

        case Ds_ColorWriteEnable: {
            uint32_t d3dValue = (value & 0x1) != 0;

            if (value & 0x4) {
                d3dValue |= D3DCOLORWRITEENABLE_GREEN;
            }

            if (value & 0x2) {
                d3dValue |= D3DCOLORWRITEENABLE_BLUE;
            }

            if (value & 0x8) {
                d3dValue |= D3DCOLORWRITEENABLE_ALPHA;
            }

            this->m_d3dDevice->SetRenderState(D3DRS_COLORWRITEENABLE, d3dValue);
            break;
        }

        case Ds_Lighting:
            this->m_d3dDevice->SetRenderState(D3DRS_LIGHTING, value);
            break;

        case Ds_SpecularEnable:
            this->m_d3dDevice->SetRenderState(D3DRS_SPECULARENABLE, value);
            break;

        case Ds_CullMode:
            this->m_d3dDevice->SetRenderState(D3DRS_CULLMODE, value);
            break;

        case Ds_ClipPlaneEnable:
            this->m_d3dDevice->SetRenderState(D3DRS_CLIPPLANEENABLE, value);
            break;

        case Ds_ZFunc:
            this->m_d3dDevice->SetRenderState(D3DRS_ZFUNC, value);
            break;

        case Ds_PointScaleA:
            this->m_d3dDevice->SetRenderState(D3DRS_POINTSCALE_A, value);
            break;

        case Ds_PointScaleB:
            this->m_d3dDevice->SetRenderState(D3DRS_POINTSCALE_B, value);
            break;

        case Ds_PointScaleC:
            this->m_d3dDevice->SetRenderState(D3DRS_POINTSCALE_C, value);
            break;

        case Ds_PointScaleEnable:
            this->m_d3dDevice->SetRenderState(D3DRS_POINTSCALEENABLE, value);
            break;

        default:
            break;
    }

    this->m_deviceStates[state] = value;
}

// VERIFY: 57f6f06a auto
// OFFSET: 0x006A80A0
void CGxDeviceD3d9Ex::ISetTexCoordIndex(uint32_t tmu, int32_t texGen, uint32_t coord) {
    EDeviceState state = static_cast<EDeviceState>(Ds_TssTexCoordIndex0 + tmu);

    switch (texGen) {
        case GxTexGen_Disabled:
            this->DsSet(state, coord);
            break;

        case GxTexGen_ObjectLinear:
        case GxTexGen_World:
        case GxTexGen_View:
            this->DsSet(state, tmu | D3DTSS_TCI_CAMERASPACEPOSITION);
            break;

        case GxTexGen_ReflectionMap:
        case GxTexGen_SphereMap:
            this->DsSet(state, tmu | D3DTSS_TCI_CAMERASPACEREFLECTIONVECTOR);
            break;

        case GxTexGen_Normal:
            this->DsSet(state, tmu | D3DTSS_TCI_CAMERASPACENORMAL);
            break;

        default:
            break;
    }
}

// VERIFY: b9e56eef auto
// OFFSET: 0x006A8130
void CGxDeviceD3d9Ex::ISetColorOp(uint32_t tmu, uint32_t op) {
    if (tmu < static_cast<uint32_t>(this->m_caps.m_numTmus)) {
        this->DsSet(static_cast<EDeviceState>(Ds_TssColorOp0 + tmu), s_texOp[op]);
        this->DsSet(static_cast<EDeviceState>(Ds_TssColorArg10 + tmu), s_texArgs[op][0]);
        this->DsSet(static_cast<EDeviceState>(Ds_TssColorArg20 + tmu), s_texArgs[op][1]);
    }
}

// VERIFY: fa702a19 auto
// OFFSET: 0x006A8190
void CGxDeviceD3d9Ex::ISetAlphaOp(uint32_t tmu, uint32_t op) {
    if (tmu < static_cast<uint32_t>(this->m_caps.m_numTmus)) {
        this->DsSet(static_cast<EDeviceState>(Ds_TssAlphaOp0 + tmu), s_texOp[op]);
        this->DsSet(static_cast<EDeviceState>(Ds_TssAlphaArg10 + tmu), s_texArgs[op][0]);
        this->DsSet(static_cast<EDeviceState>(Ds_TssAlphaArg20 + tmu), s_texArgs[op][1]);
    }
}

// VERIFY: 262fdea4 auto
// OFFSET: 0x006A81F0
void CGxDeviceD3d9Ex::ISetMaterial(CImVector diffuse, CImVector emissive, CImVector specular, float specularExp) {
    s_d3dMaterial.Diffuse.r = diffuse.r * (1.0f / 255.0f);
    s_d3dMaterial.Diffuse.g = diffuse.g * (1.0f / 255.0f);
    s_d3dMaterial.Diffuse.b = diffuse.b * (1.0f / 255.0f);
    s_d3dMaterial.Diffuse.a = diffuse.a * (1.0f / 255.0f);
    s_d3dMaterial.Ambient = s_d3dMaterial.Diffuse;
    s_d3dMaterial.Emissive.r = emissive.r * (1.0f / 255.0f);
    s_d3dMaterial.Emissive.g = emissive.g * (1.0f / 255.0f);
    s_d3dMaterial.Emissive.b = emissive.b * (1.0f / 255.0f);
    s_d3dMaterial.Emissive.a = emissive.a * (1.0f / 255.0f);
    s_d3dMaterial.Specular.r = specular.r * (1.0f / 255.0f);
    s_d3dMaterial.Specular.g = specular.g * (1.0f / 255.0f);
    s_d3dMaterial.Specular.b = specular.b * (1.0f / 255.0f);
    s_d3dMaterial.Specular.a = specular.a * (1.0f / 255.0f);
    s_d3dMaterial.Power = specularExp;
    this->m_d3dDevice->SetMaterial(&s_d3dMaterial);
}

// VERIFY: 389a2fef manual
// OFFSET: 0x006A8340
void CGxDeviceD3d9Ex::IStateSyncLights() {
    if (this->m_appRenderStates[GxRs_Lighting].m_value.m_data.i[0]) {
        if (this->m_ambientOnlyMode) {
            this->m_ambientOnlyMode = 0;
        }

        this->DsSet(Ds_Lighting, this->m_appMasterEnables & (1 << GxMasterEnable_Lighting));
        this->DsSet(Ds_Ambient, 0);

        for (uint32_t i = 0; i < 4; i++) {
            CGxApiLight& light = this->m_lights[i];

            if (!light.m_flags) {
                continue;
            }

            if (light.m_flags & CGxApiLight::FIELD_ENABLE) {
                if (!light.m_enable) {
                    light.m_flags &= ~CGxApiLight::FIELD_ENABLE;
                    this->m_d3dDevice->LightEnable(i, FALSE);
                    continue;
                }

                this->m_d3dDevice->LightEnable(i, TRUE);
            } else if (!light.m_enable) {
                continue;
            }

            if (light.m_dir.w == 1.0f) {
                s_d3dLight.Type = D3DLIGHT_POINT;
                s_d3dLight.Position.x = light.m_dir.x;
                s_d3dLight.Position.y = light.m_dir.y;
                s_d3dLight.Position.z = light.m_dir.z;
            } else {
                s_d3dLight.Type = D3DLIGHT_DIRECTIONAL;
                s_d3dLight.Direction.x = light.m_dir.x;
                s_d3dLight.Direction.y = light.m_dir.y;
                s_d3dLight.Direction.z = light.m_dir.z;
            }

            s_d3dLight.Diffuse.r = light.m_dirColor.x;
            s_d3dLight.Diffuse.g = light.m_dirColor.y;
            s_d3dLight.Diffuse.b = light.m_dirColor.z;
            s_d3dLight.Diffuse.a = 1.0f;
            s_d3dLight.Ambient.r = light.m_ambColor.x;
            s_d3dLight.Ambient.g = light.m_ambColor.y;
            s_d3dLight.Ambient.b = light.m_ambColor.z;
            s_d3dLight.Ambient.a = 0.0f;
            s_d3dLight.Specular.r = light.m_specColor.x;
            s_d3dLight.Specular.g = light.m_specColor.y;
            s_d3dLight.Specular.b = light.m_specColor.z;
            s_d3dLight.Specular.a = 0.0f;
            s_d3dLight.Range = 10000.0f;
            s_d3dLight.Falloff = 1.0f;
            s_d3dLight.Attenuation0 = light.m_constantAttenuation;
            s_d3dLight.Attenuation1 = light.m_linearAttenuation;
            s_d3dLight.Attenuation2 = light.m_quadraticAttenuation;
            this->m_d3dDevice->SetLight(i, &s_d3dLight);

            light.m_flags &= ~light.m_flags;
        }

        return;
    }

    if ((this->m_primVertexMask & (1 << GxVA_Color0)) || this->m_appRenderStates[GxRs_MatDiffuse].m_value.m_data.u[0] == 0xFFFFFFFF) {
        if (this->m_ambientOnlyMode) {
            this->m_ambientOnlyMode = 0;
        }

        this->DsSet(Ds_Lighting, 0);
        this->DsSet(Ds_Ambient, 0);
    } else {
        if (!this->m_ambientOnlyMode) {
            this->m_ambientOnlyMode = 1;

            for (uint32_t i = 0; i < 4; i++) {
                this->m_d3dDevice->LightEnable(i, FALSE);

                if (this->m_lights[i].m_enable) {
                    this->m_lights[i].m_flags |= CGxApiLight::FIELD_ENABLE;
                } else {
                    this->m_lights[i].m_flags &= ~CGxApiLight::FIELD_ENABLE;
                }
            }
        }

        this->DsSet(Ds_Lighting, 1);
        this->DsSet(Ds_Ambient, 0xFFFFFFFF);
    }
}

// VERIFY: 00924f5d manual
// OFFSET: 0x006A8670
void CGxDeviceD3d9Ex::IStateSyncMaterial() {
    uint32_t emissiveSource;

    if (this->m_primVertexMask & (1 << GxVA_Color0)) {
        int32_t colorMaterial = this->m_appRenderStates[GxRs_ColorMaterial].m_value.m_data.i[0];
        this->DsSet(Ds_AmbientMaterialSource, colorMaterial == 0);
        this->DsSet(Ds_DiffuseMaterialSource, colorMaterial == 0);
        this->DsSet(Ds_SpecularMaterialSource, colorMaterial == 1);
        emissiveSource = colorMaterial == 2;
    } else {
        emissiveSource = 0;
        this->DsSet(Ds_AmbientMaterialSource, 0);
        this->DsSet(Ds_DiffuseMaterialSource, 0);
        this->DsSet(Ds_SpecularMaterialSource, 0);
    }

    this->DsSet(Ds_EmissiveMaterialSource, emissiveSource);
}

// VERIFY: d69b06f7 auto
// OFFSET: 0x006A87C0
void CGxDeviceD3d9Ex::IStateSyncXforms() {
    if (this->m_xforms[GxXform_Projection].m_dirty) {
        this->m_d3dDevice->SetTransform(D3DTS_PROJECTION, reinterpret_cast<const D3DMATRIX*>(&this->m_projNative));
        this->m_xforms[GxXform_Projection].m_dirty = 0;
    }

    if (this->m_xforms[GxXform_View].m_dirty) {
        CGxMatrixStack& view = this->m_xforms[GxXform_View];
        this->m_d3dDevice->SetTransform(D3DTS_VIEW, reinterpret_cast<const D3DMATRIX*>(&view.m_mtx[view.m_level]));
        view.m_dirty = 0;
    }

    if (this->m_xforms[GxXform_World].m_dirty) {
        this->IXformSetWorld();
    }

    for (uint32_t i = 0; i < static_cast<uint32_t>(this->m_caps.m_numTmus); i++) {
        if (this->m_xforms[i].m_dirty || this->m_texGen[i].m_dirty) {
            this->IXformSetTex(i);
        }
    }
}

// VERIFY: b4ef7d54 manual
// OFFSET: 0x006A8870
void CGxDeviceD3d9Ex::ISetTexture(uint32_t tmu, CGxTex* texId) {
    if (tmu >= 16) {
        return;
    }

    if (texId) {
        HoT::Profiler::Count(HoT::Profiler::Counter::TexBinds);
        this->ITexMarkAsUpdated(texId);
        this->ITexTouch(texId);
        this->m_d3dDevice->SetTexture(tmu, static_cast<IDirect3DBaseTexture9*>(texId->m_apiSpecificData));

        const D3DTEXTUREFILTERTYPE* filter = s_filterModes[texId->m_flags.m_filter];
        this->DsSet(static_cast<EDeviceState>(Ds_TssMinFilter0 + tmu), filter[0]);
        this->DsSet(static_cast<EDeviceState>(Ds_TssMagFilter0 + tmu), filter[1]);
        this->DsSet(static_cast<EDeviceState>(Ds_TssMipFilter0 + tmu), filter[2]);
        this->DsSet(static_cast<EDeviceState>(Ds_TssWrapU0 + tmu), s_wrapModes[texId->m_flags.m_wrapU]);
        this->DsSet(static_cast<EDeviceState>(Ds_TssWrapV0 + tmu), s_wrapModes[texId->m_flags.m_wrapV]);
        this->DsSet(static_cast<EDeviceState>(Ds_TssMaxAnisotropy0 + tmu), texId->m_flags.m_maxAnisotropy);

        if (tmu < 8) {
            if (!this->m_appRenderStates[GxRs_PixelShader].m_value.m_data.i[0] && !this->m_texEnabled[tmu]) {
                this->ISetColorOp(tmu, this->m_appRenderStates[GxRs_ColorOp0 + tmu].m_value.m_data.i[0]);
                this->ISetAlphaOp(tmu, this->m_appRenderStates[GxRs_AlphaOp0 + tmu].m_value.m_data.i[0]);
                this->m_appRenderStates[GxRs_ColorOp0 + tmu].m_dirty = 0;
                this->m_appRenderStates[GxRs_AlphaOp0 + tmu].m_dirty = 0;
            }

            this->m_texEnabled[tmu] = true;
        }
    } else {
        this->m_d3dDevice->SetTexture(tmu, nullptr);

        if (tmu < 8) {
            if (!this->m_appRenderStates[GxRs_PixelShader].m_value.m_data.i[0] && this->m_texEnabled[tmu]) {
                this->DsSet(static_cast<EDeviceState>(Ds_TssColorOp0 + tmu), D3DTOP_DISABLE);
                this->DsSet(static_cast<EDeviceState>(Ds_TssAlphaOp0 + tmu), D3DTOP_DISABLE);
            }

            this->m_texEnabled[tmu] = false;
        }
    }
}

// VERIFY: 34e09d1a manual
// OFFSET: 0x006A8A60
void CGxDeviceD3d9Ex::ISetTexCoord(uint32_t tmu, uint32_t coord) {
    if (tmu < static_cast<uint32_t>(this->m_caps.m_numTmus)) {
        this->ISetTexCoordIndex(tmu, this->m_appRenderStates[GxRs_TexGen0 + tmu].m_value.m_data.i[0], coord);
    }
}

// VERIFY: d57c37c0 manual
// OFFSET: 0x006A8A90
void CGxDeviceD3d9Ex::ISetTexGen(uint32_t tmu, int32_t texGen) {
    if (tmu >= static_cast<uint32_t>(this->m_caps.m_numTmus)) {
        return;
    }

    this->ISetTexCoordIndex(tmu, texGen, this->m_appRenderStates[GxRs_TextureCoord0 + tmu].m_value.m_data.i[0]);

    C44Matrix matrix;

    if (texGen == GxTexGen_ObjectLinear || texGen == GxTexGen_World) {
        CGxMatrixStack& view = this->m_xforms[GxXform_View];
        matrix = view.m_mtx[view.m_level];
        matrix = matrix.AffineInverse();

        if (texGen == GxTexGen_ObjectLinear) {
            CGxMatrixStack& world = this->m_xforms[GxXform_World];
            matrix = matrix * world.m_mtx[world.m_level].Inverse();
        }
    } else if (texGen == GxTexGen_SphereMap) {
        matrix.a0 = 0.5f;
        matrix.b1 = 0.5f;
        matrix.d0 = 0.5f;
        matrix.d1 = 0.5f;
    } else {
        this->m_texGen[tmu].Identity();
        return;
    }

    CGxMatrixStack& stack = this->m_texGen[tmu];
    stack.m_dirty = 1;
    stack.m_flags[stack.m_level] &= ~CGxMatrixStack::F_Identity;
    stack.m_mtx[stack.m_level] = matrix;
}

// VERIFY: 2a15c7ca manual
// OFFSET: 0x006A8BD0
void CGxDeviceD3d9Ex::IRsSendToHw(EGxRenderState which) {
    HoT::Profiler::Count(HoT::Profiler::Counter::RenderStates);
    CGxStateBom& value = this->m_appRenderStates[which].m_value;

    switch (which) {
        case GxRs_PolygonOffset:
            if (this->m_caps.m_depthBias) {
                float bias = -value.m_data.f[0];
                this->m_d3dDevice->SetRenderState(D3DRS_DEPTHBIAS, *reinterpret_cast<DWORD*>(&bias));
            }

            break;

        case GxRs_MatDiffuse:
        case GxRs_MatEmissive:
        case GxRs_MatSpecular:
        case GxRs_MatSpecularExp: {
            CImVector diffuse;
            CImVector emissive;
            CImVector specular;
            *reinterpret_cast<uint32_t*>(&diffuse) = this->m_appRenderStates[GxRs_MatDiffuse].m_value.m_data.u[0];
            *reinterpret_cast<uint32_t*>(&emissive) = this->m_appRenderStates[GxRs_MatEmissive].m_value.m_data.u[0];
            *reinterpret_cast<uint32_t*>(&specular) = this->m_appRenderStates[GxRs_MatSpecular].m_value.m_data.u[0];
            this->ISetMaterial(diffuse, emissive, specular, this->m_appRenderStates[GxRs_MatSpecularExp].m_value.m_data.f[0]);

            this->m_appRenderStates[GxRs_MatDiffuse].m_dirty = 0;
            this->m_appRenderStates[GxRs_MatEmissive].m_dirty = 0;
            this->m_appRenderStates[GxRs_MatSpecular].m_dirty = 0;
            this->m_appRenderStates[GxRs_MatSpecularExp].m_dirty = 0;

            uint32_t specularEnable = 0;

            if (this->m_appRenderStates[GxRs_MatSpecularExp].m_value.m_data.f[0] > 0.0f && this->m_appRenderStates[GxRs_MatSpecular].m_value.m_data.i[0]) {
                specularEnable = 1;
            }

            this->DsSet(Ds_SpecularEnable, specularEnable);
            break;
        }

        case GxRs_NormalizeNormals:
            if (s_normalizeNormals != value.m_data.u[0]) {
                this->m_d3dDevice->SetRenderState(D3DRS_NORMALIZENORMALS, value.m_data.u[0]);
                s_normalizeNormals = value.m_data.u[0];
            }

            break;

        case GxRs_BlendingMode: {
            uint32_t mode = value.m_data.u[0];

            if (mode < 2) {
                this->DsSet(Ds_AlphaBlendEnable, 0);
            } else {
                this->DsSet(Ds_AlphaBlendEnable, 1);
                this->DsSet(Ds_SrcBlend, s_srcBlend[mode]);
                this->DsSet(Ds_DstBlend, s_dstBlend[mode]);
            }

            break;
        }

        case GxRs_AlphaRef: {
            int32_t alphaRef = value.m_data.i[0];

            if (alphaRef > 0) {
                this->DsSet(Ds_AlphaRef, alphaRef);
                this->DsSet(Ds_AlphaTestEnable, 1);
            } else {
                this->DsSet(Ds_AlphaTestEnable, 0);
            }

            break;
        }

        case GxRs_FogStart:
            this->m_d3dDevice->SetRenderState(D3DRS_FOGSTART, value.m_data.u[0]);
            break;

        case GxRs_FogEnd:
            this->m_d3dDevice->SetRenderState(D3DRS_FOGEND, value.m_data.u[0]);
            break;

        case GxRs_FogColor:
            this->m_d3dDevice->SetRenderState(D3DRS_FOGCOLOR, value.m_data.u[0]);
            break;

        case GxRs_Lighting: {
            uint32_t enable = 0;

            if (this->m_appMasterEnables & (1 << GxMasterEnable_Lighting)) {
                enable = value.m_data.i[0] != 0;
            }

            this->DsSet(Ds_Lighting, enable);
            break;
        }

        case GxRs_Fog: {
            uint32_t enable = 0;

            if (this->m_appMasterEnables & (1 << GxMasterEnable_Fog)) {
                enable = value.m_data.i[0] != 0;
            }

            this->DsSet(Ds_FogEnable, enable);
            break;
        }

        case GxRs_DepthTest:
        case GxRs_DepthFunc: {
            uint32_t func;

            if ((this->m_appMasterEnables & (1 << GxMasterEnable_DepthTest)) && this->m_appRenderStates[GxRs_DepthTest].m_value.m_data.i[0]) {
                func = s_cmpFunc[this->m_appRenderStates[GxRs_DepthFunc].m_value.m_data.i[0]];
            } else {
                func = D3DCMP_ALWAYS;
            }

            this->DsSet(Ds_ZFunc, func);
            this->m_appRenderStates[GxRs_DepthTest].m_dirty = 0;
            this->m_appRenderStates[GxRs_DepthFunc].m_dirty = 0;
            break;
        }

        case GxRs_DepthWrite: {
            uint32_t enable = 0;

            if (this->m_appMasterEnables & (1 << GxMasterEnable_DepthWrite)) {
                enable = value.m_data.i[0] != 0;
            }

            this->DsSet(Ds_ZWriteEnable, enable);
            break;
        }

        case GxRs_ColorWrite: {
            uint32_t mask = 0;

            if (this->m_appMasterEnables & (1 << GxMasterEnable_ColorWrite)) {
                mask = value.m_data.u[0];
            }

            this->DsSet(Ds_ColorWriteEnable, mask);
            break;
        }

        case GxRs_Culling: {
            uint32_t cull = 0;

            if (this->m_appMasterEnables & (1 << GxMasterEnable_Culling)) {
                cull = value.m_data.i[0];

                if (value.m_data.i[0] > 2) {
                    cull = 2;
                }
            }

            this->DsSet(Ds_CullMode, s_cullMode[cull]);
            break;
        }

        case GxRs_ClipPlaneMask:
            this->DsSet(Ds_ClipPlaneEnable, value.m_data.u[0]);
            break;

        case GxRs_Multisample:
            this->m_d3dDevice->SetRenderState(D3DRS_MULTISAMPLEANTIALIAS, value.m_data.i[0] != 0);
            break;

        case GxRs_ScissorTest:
            this->m_d3dDevice->SetRenderState(D3DRS_SCISSORTESTENABLE, value.m_data.i[0] != 0);
            break;

        case GxRs_Texture0:
        case GxRs_Texture1:
        case GxRs_Texture2:
        case GxRs_Texture3:
        case GxRs_Texture4:
        case GxRs_Texture5:
        case GxRs_Texture6:
        case GxRs_Texture7:
        case GxRs_Texture8:
        case GxRs_Texture9:
        case GxRs_Texture10:
        case GxRs_Texture11:
        case GxRs_Texture12:
        case GxRs_Texture13:
        case GxRs_Texture14:
        case GxRs_Texture15:
            this->ISetTexture(which - GxRs_Texture0, static_cast<CGxTex*>(value.m_data.p));
            break;

        case GxRs_ColorOp0:
        case GxRs_ColorOp1:
        case GxRs_ColorOp2:
        case GxRs_ColorOp3:
        case GxRs_ColorOp4:
        case GxRs_ColorOp5:
        case GxRs_ColorOp6:
        case GxRs_ColorOp7:
            this->ISetColorOp(which - GxRs_ColorOp0, value.m_data.u[0]);
            break;

        case GxRs_AlphaOp0:
        case GxRs_AlphaOp1:
        case GxRs_AlphaOp2:
        case GxRs_AlphaOp3:
        case GxRs_AlphaOp4:
        case GxRs_AlphaOp5:
        case GxRs_AlphaOp6:
        case GxRs_AlphaOp7:
            this->ISetAlphaOp(which - GxRs_AlphaOp0, value.m_data.u[0]);
            break;

        case GxRs_TexGen0:
        case GxRs_TexGen1:
        case GxRs_TexGen2:
        case GxRs_TexGen3:
        case GxRs_TexGen4:
        case GxRs_TexGen5:
        case GxRs_TexGen6:
        case GxRs_TexGen7:
            this->ISetTexGen(which - GxRs_TexGen0, value.m_data.i[0]);
            break;

        case GxRs_TextureCoord0:
        case GxRs_TextureCoord1:
        case GxRs_TextureCoord2:
        case GxRs_TextureCoord3:
        case GxRs_TextureCoord4:
        case GxRs_TextureCoord5:
        case GxRs_TextureCoord6:
        case GxRs_TextureCoord7:
            this->ISetTexCoord(which - GxRs_TextureCoord0, value.m_data.u[0]);
            break;

        case GxRs_VertexShader:
            this->IBindVertexShader(static_cast<CGxShader*>(value.m_data.p));
            break;

        case GxRs_PixelShader:
            this->IBindPixelShader(static_cast<CGxShader*>(value.m_data.p));
            break;

        case GxRs_PointScale: {
            float pointScale = value.m_data.f[0];
            const C3Vector& attenuation = *reinterpret_cast<const C3Vector*>(this->m_appRenderStates[GxRs_PointScaleAttenuation].m_value.m_data.f);

            if (attenuation != CGxDevice::s_pointScaleAttenuation) {
                const CRect& window = this->DeviceCurWindow();
                pointScale = pointScale / ((1.0f - this->m_viewport.m_y.m_l) * window.maxY - (1.0f - this->m_viewport.m_y.m_h) * window.maxY);
            }

            this->m_d3dDevice->SetRenderState(D3DRS_POINTSIZE, *reinterpret_cast<DWORD*>(&pointScale));
            break;
        }

        case GxRs_PointScaleAttenuation: {
            const C3Vector& attenuation = *reinterpret_cast<const C3Vector*>(value.m_data.f);
            uint32_t enable = attenuation != CGxDevice::s_pointScaleAttenuation;

            this->DsSet(Ds_PointScaleEnable, enable);

            if (enable) {
                this->DsSet(Ds_PointScaleA, value.m_data.u[0]);
                this->DsSet(Ds_PointScaleB, value.m_data.u[1]);
                this->DsSet(Ds_PointScaleC, value.m_data.u[2]);
            }

            break;
        }

        case GxRs_PointScaleMin:
            this->m_d3dDevice->SetRenderState(D3DRS_POINTSIZE_MIN, value.m_data.u[0]);
            break;

        case GxRs_PointScaleMax:
            this->m_d3dDevice->SetRenderState(D3DRS_POINTSIZE_MAX, value.m_data.u[0]);
            break;

        case GxRs_PointSprite:
            this->m_d3dDevice->SetRenderState(D3DRS_POINTSPRITEENABLE, value.m_data.i[0] != 0);
            break;

        case GxRs_BlendFactor: {
            uint32_t factor = static_cast<uint32_t>(value.m_data.f[0] * 255.0f);
            this->m_d3dDevice->SetRenderState(D3DRS_BLENDFACTOR, (((((factor << 8) | factor) << 8) | factor) << 8) | factor);
            break;
        }

        default:
            break;
    }
}

// VERIFY: 50a2ed8d manual
// OFFSET: 0x006A94E0
LPDIRECT3DVERTEXDECLARATION9 CGxDeviceD3d9Ex::ICreateD3dVertexDecl(const D3DVERTEXELEMENT9* elements, uint32_t count) {
    if (this->m_primVertexFormat < GxVertexBufferFormats_Last) {
        if (!this->m_d3dVertexDecl[this->m_primVertexFormat]) {
            this->m_d3dDevice->CreateVertexDeclaration(elements, &this->m_d3dVertexDecl[this->m_primVertexFormat]);
        }

        return this->m_d3dVertexDecl[this->m_primVertexFormat];
    }

    for (uint32_t i = 0; i < this->m_gxVertexDecl.Count(); i++) {
        if (this->m_gxVertexDecl[i].Compare(elements, count)) {
            return this->m_gxVertexDecl[i].m_d3dDecl;
        }
    }

    GxVertexDecl* decl = this->m_gxVertexDecl.New();
    decl->m_count = count;
    memcpy(decl->m_elements, elements, sizeof(D3DVERTEXELEMENT9) * count);
    this->m_d3dDevice->CreateVertexDeclaration(elements, &decl->m_d3dDecl);

    return decl->m_d3dDecl;
}

// VERIFY: eefcb5a6 manual
// OFFSET: 0x006A9620
void CGxDeviceD3d9Ex::IStateSyncVertexPtrs() {
    if (this->m_primVertexFormat < GxVertexBufferFormats_Last && this->m_d3dVertexDecl[this->m_primVertexFormat]) {
        LPDIRECT3DVERTEXDECLARATION9 decl = this->m_d3dVertexDecl[this->m_primVertexFormat];
        CGxBuf* buf = this->m_primVertexBuf;

        if (this->m_d3dCurrentVertexDecl != decl) {
            this->m_d3dDevice->SetVertexDeclaration(decl);
            this->m_d3dCurrentVertexDecl = decl;
        }

        this->ISetVertexBuffer(0, static_cast<LPDIRECT3DVERTEXBUFFER9>(buf->m_pool->m_apiSpecific), buf->m_index, this->m_primVertexSize);
        this->m_d3dStreamCount = 1;
        this->m_d3dInstanceStreams = 0;

        return;
    }

    CGxBuf** streamBufs = static_cast<CGxBuf**>(_alloca(sizeof(CGxBuf*) * GxVAs_Last));
    uint32_t* streamStrides = static_cast<uint32_t*>(_alloca(sizeof(uint32_t) * GxVAs_Last));
    uint32_t streamCount = 0;
    uint32_t instanceStreams = 0;

    memset(streamBufs, 0, sizeof(CGxBuf*) * GxVAs_Last);
    memset(streamStrides, 0, sizeof(uint32_t) * GxVAs_Last);

    D3DVERTEXELEMENT9 elements[GxVAs_Last + 1];
    uint32_t elementCount = 0;

    for (uint32_t i = 0; i < GxVAs_Last; i++) {
        if (!(this->m_primVertexMask & (1 << i))) {
            continue;
        }

        uint32_t stream;

        for (stream = 0; stream < streamCount; stream++) {
            if (streamBufs[stream] == this->m_primVertexFormatBuf[i]) {
                break;
            }
        }

        if (stream == streamCount) {
            streamBufs[streamCount++] = this->m_primVertexFormatBuf[i];
        }

        if (this->m_primInstanceMask & (1 << i)) {
            instanceStreams |= 1 << stream;
        }

        const CGxVertexAttrib& attrib = this->m_primVertexFormatAttrib[i];
        streamStrides[stream] += s_gxAttribToD3dAttribSize[attrib.m_type];

        D3DVERTEXELEMENT9& element = elements[elementCount++];
        element.Stream = static_cast<WORD>(stream);
        element.Offset = static_cast<WORD>(attrib.m_offset);
        element.Type = static_cast<BYTE>(s_gxAttribToD3dAttribType[attrib.m_type]);
        element.Method = D3DDECLMETHOD_DEFAULT;
        element.Usage = static_cast<BYTE>(s_gxAttribToD3dAttribUsage[attrib.m_attrib]);
        element.UsageIndex = static_cast<BYTE>(s_gxAttribToD3dAttribUsageIndex[attrib.m_attrib]);
    }

    D3DVERTEXELEMENT9 end = D3DDECL_END();
    elements[elementCount] = end;

    LPDIRECT3DVERTEXDECLARATION9 decl = this->ICreateD3dVertexDecl(elements, elementCount + 1);

    if (this->m_d3dCurrentVertexDecl != decl) {
        this->m_d3dDevice->SetVertexDeclaration(decl);
        this->m_d3dCurrentVertexDecl = decl;
    }

    for (uint32_t stream = 0; stream < streamCount; stream++) {
        CGxBuf* buf = streamBufs[stream];
        // FIX: BaseVertexIndex does not reach per-instance streams, so they bind at their real offset.
        this->ISetVertexBuffer(stream, static_cast<LPDIRECT3DVERTEXBUFFER9>(buf->m_pool->m_apiSpecific), buf->m_index, streamStrides[stream], instanceStreams & (1 << stream));
    }

    this->m_d3dStreamCount = streamCount;
    this->m_d3dInstanceStreams = instanceStreams;
}

// VERIFY: e679bca0 manual
// OFFSET: 0x006A9860
void CGxDeviceD3d9Ex::IStateSync() {
    int32_t hwVertexShader = this->m_hwRenderStates[GxRs_VertexShader].m_data.i[0];

    this->IShaderConstantsFlush();
    this->IRsSync(0);

    if (!hwVertexShader || !this->m_appRenderStates[GxRs_VertexShader].m_value.m_data.i[0]) {
        this->IStateSyncLights();
        this->IStateSyncMaterial();
        this->IStateSyncXforms();
    }

    this->IStateSyncEnables();
    this->IStateSyncClipPlanes();
    this->IStateSyncScissorRect();
    this->IStateSyncVertexPtrs();

    if (this->m_primIndexDirty) {
        this->m_primIndexDirty = 0;

        LPDIRECT3DINDEXBUFFER9 indexBuffer = static_cast<LPDIRECT3DINDEXBUFFER9>(this->m_primIndexBuf->m_pool->m_apiSpecific);

        if (this->m_d3dCurrentIndexBuf != indexBuffer) {
            this->m_d3dDevice->SetIndices(indexBuffer);
            this->m_d3dCurrentIndexBuf = indexBuffer;
        }
    }

    if (this->m_viewportDirty) {
        this->IXformSetViewport();
    }
}

// VERIFY: 7bd7649a auto
// OFFSET: 0x006A9D90
void CGxDeviceD3d9Ex::IXformSetWorld() {
    CGxMatrixStack& world = this->m_xforms[GxXform_World];

    if (!s_isIdent || !(world.m_flags[world.m_level] & CGxMatrixStack::F_Identity)) {
        this->m_d3dDevice->SetTransform(D3DTS_WORLD, reinterpret_cast<const D3DMATRIX*>(&world.m_mtx[world.m_level]));
    }

    int32_t isIdent = world.m_flags[world.m_level] & CGxMatrixStack::F_Identity;
    world.m_dirty = 0;
    s_isIdent = isIdent;
}

// VERIFY: e2eaab0e manual
// OFFSET: 0x006A9E10
void CGxDeviceD3d9Ex::IXformSetTex(uint32_t tmu) {
    uint32_t flags = D3DTTFF_DISABLE;
    D3DTRANSFORMSTATETYPE state = static_cast<D3DTRANSFORMSTATETYPE>(D3DTS_TEXTURE0 + tmu);
    CGxMatrixStack& texGen = this->m_texGen[tmu];
    CGxMatrixStack& xform = this->m_xforms[tmu];

    switch (g_theGxDevicePtr->m_appRenderStates[GxRs_TextureShader0 + tmu].m_value.m_data.i[0]) {
        case 0:
            if (texGen.m_flags[texGen.m_level] & CGxMatrixStack::F_Identity) {
                this->m_d3dDevice->SetTransform(state, reinterpret_cast<const D3DMATRIX*>(&texGen.m_mtx[texGen.m_level]));
            } else {
                this->m_d3dDevice->SetTransform(state, reinterpret_cast<const D3DMATRIX*>(&texGen.m_mtx[texGen.m_level]));
                flags = D3DTTFF_COUNT3;
            }

            break;

        case 1: {
            C44Matrix product = texGen.m_mtx[texGen.m_level] * xform.m_mtx[xform.m_level];
            C44Matrix matrix = product;

            if (this->m_appRenderStates[GxRs_TexGen0 + tmu].m_value.m_data.i[0]) {
                flags = D3DTTFF_COUNT3;
            } else {
                flags = D3DTTFF_COUNT2;
                matrix.c0 = product.d0;
                matrix.c1 = product.d1;
            }

            this->m_d3dDevice->SetTransform(state, reinterpret_cast<const D3DMATRIX*>(&matrix));
            break;
        }

        case 2: {
            C44Matrix matrix = texGen.m_mtx[texGen.m_level] * xform.m_mtx[xform.m_level];
            this->m_d3dDevice->SetTransform(state, reinterpret_cast<const D3DMATRIX*>(&matrix));
            flags = D3DTTFF_COUNT3 | D3DTTFF_PROJECTED;
            break;
        }

        default:
            break;
    }

    this->DsSet(static_cast<EDeviceState>(Ds_TssTexTransformFlags0 + tmu), flags);
    xform.m_dirty = 0;
    texGen.m_dirty = 0;
}

// VERIFY: a7fd2b55 manual
// OFFSET: 0x006AA210
void CGxDeviceD3d9Ex::IBindPixelShader(CGxShader* shader) {
    HoT::Profiler::Count(HoT::Profiler::Counter::PixelShaderBinds);
    if (shader) {
        if (!shader->m_loaded) {
            this->IShaderCreatePixel(shader);
        }

        this->m_d3dDevice->SetPixelShader(static_cast<LPDIRECT3DPIXELSHADER9>(shader->m_apiSpecific));
        return;
    }

    this->m_d3dDevice->SetPixelShader(nullptr);

    for (uint32_t i = 0; i < 8; i++) {
        if (this->m_texEnabled[i]) {
            this->ISetColorOp(i, this->m_appRenderStates[GxRs_ColorOp0 + i].m_value.m_data.u[0]);
            this->ISetAlphaOp(i, this->m_appRenderStates[GxRs_AlphaOp0 + i].m_value.m_data.u[0]);
        } else {
            this->DsSet(static_cast<EDeviceState>(Ds_TssColorOp0 + i), D3DTOP_DISABLE);
            this->DsSet(static_cast<EDeviceState>(Ds_TssAlphaOp0 + i), D3DTOP_DISABLE);
        }

        this->m_appRenderStates[GxRs_ColorOp0 + i].m_dirty = 0;
        this->m_appRenderStates[GxRs_AlphaOp0 + i].m_dirty = 0;
    }
}

// VERIFY: 9f9fe48f manual
// OFFSET: 0x006A99E0
void CGxDeviceD3d9Ex::IXformSetViewport() {
    const CRect& window = this->DeviceCurWindow();
    D3DVIEWPORT9 viewport;

    viewport.X = static_cast<DWORD>(this->m_viewport.m_x.m_l * window.maxX + 0.5f);
    viewport.Y = static_cast<DWORD>((1.0f - this->m_viewport.m_y.m_h) * window.maxY + 0.5f);
    viewport.Width = static_cast<DWORD>(this->m_viewport.m_x.m_h * window.maxX - viewport.X + 0.5f);
    viewport.Height = static_cast<DWORD>((1.0f - this->m_viewport.m_y.m_l) * window.maxY - viewport.Y + 0.5f);
    viewport.MinZ = this->m_viewport.m_z.m_l;
    viewport.MaxZ = this->m_viewport.m_z.m_h;

    if (this->m_textureTarget[0].m_apiSpecific || this->m_textureTarget[1].m_apiSpecific) {
        viewport.Y = static_cast<DWORD>(window.maxY * this->m_viewport.m_y.m_l);
    }

    this->m_d3dDevice->SetViewport(&viewport);
    this->m_viewportDirty = 0;
}

// VERIFY: 2442bb55 manual
// OFFSET: 0x006A9FE0
void CGxDeviceD3d9Ex::IShaderConstantsFlush() {
    HoT::Profiler::Count(HoT::Profiler::Counter::ConstantFlushes);
    ShadowConstants& vs = CGxDevice::s_shadowConstants[1];

    if (vs.dirtyMin <= vs.dirtyMax) {
        this->m_d3dDevice->SetVertexShaderConstantF(vs.dirtyMin, &vs.constants[vs.dirtyMin * 4], vs.dirtyMax - vs.dirtyMin + 1);
    }

    vs.dirtyMin = 255;
    vs.dirtyMax = 0;

    ShadowConstants& ps = CGxDevice::s_shadowConstants[0];

    if (ps.dirtyMin <= ps.dirtyMax) {
        this->m_d3dDevice->SetPixelShaderConstantF(ps.dirtyMin, &ps.constants[ps.dirtyMin * 4], ps.dirtyMax - ps.dirtyMin + 1);
    }

    ps.dirtyMax = 0;
    ps.dirtyMin = 255;
}

// VERIFY: 591d4da5 manual
// OFFSET: 0x006AA2F0
void CGxDeviceD3d9Ex::IBindVertexShader(CGxShader* shader) {
    HoT::Profiler::Count(HoT::Profiler::Counter::VertexShaderBinds);
    if (shader) {
        if (!shader->m_loaded) {
            this->IShaderCreateVertex(shader);
        }

        this->m_d3dDevice->SetVertexShader(static_cast<LPDIRECT3DVERTEXSHADER9>(shader->m_apiSpecific));
    } else {
        this->m_d3dDevice->SetVertexShader(nullptr);
    }
}

// VERIFY: cb6268b1 manual
// OFFSET: 0x0069FBC0
void CGxDeviceD3d9Ex::ISetPresentParms(D3DPRESENT_PARAMETERS& d3dpp, const CGxFormat& format) {
    memset(&d3dpp, 0, sizeof(d3dpp));

    if (format.m_window) {
        D3DDISPLAYMODE displayMode;

        if (FAILED(this->m_d3d->GetAdapterDisplayMode(D3DADAPTER_DEFAULT, &displayMode))) {
            displayMode.Format = this->m_desktopDisplayMode.Format;
        }

        const CRect& window = this->DeviceCurWindow();
        d3dpp.Windowed = TRUE;
        d3dpp.BackBufferWidth = static_cast<UINT>(window.maxX);
        d3dpp.BackBufferFormat = displayMode.Format;
        d3dpp.BackBufferHeight = static_cast<UINT>(window.maxY);
        d3dpp.BackBufferCount = format.m_vsync ? format.m_backBufferCount : 1;
        d3dpp.FullScreen_RefreshRateInHz = 0;
    } else {
        d3dpp.BackBufferWidth = format.m_size.x;
        d3dpp.BackBufferHeight = format.m_size.y;
        d3dpp.BackBufferFormat = s_GxFormatToD3dFormat[format.m_colorFormat];
        d3dpp.BackBufferCount = format.m_vsync ? format.m_backBufferCount : 1;
        d3dpp.FullScreen_RefreshRateInHz = format.m_refreshRate;
    }

    d3dpp.hDeviceWindow = this->m_hwnd;
    d3dpp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    d3dpp.EnableAutoDepthStencil = TRUE;
    d3dpp.AutoDepthStencilFormat = s_GxFormatToD3dFormat[format.m_depthFormat];

    switch (format.m_vsync) {
        case 1:
            d3dpp.PresentationInterval = D3DPRESENT_INTERVAL_ONE;
            break;

        case 2:
            d3dpp.PresentationInterval = format.m_window ? D3DPRESENT_INTERVAL_ONE : D3DPRESENT_INTERVAL_TWO;
            break;

        case 3:
            d3dpp.PresentationInterval = format.m_window ? D3DPRESENT_INTERVAL_ONE : D3DPRESENT_INTERVAL_THREE;
            break;

        case 4:
            d3dpp.PresentationInterval = format.m_window ? D3DPRESENT_INTERVAL_ONE : D3DPRESENT_INTERVAL_FOUR;
            break;

        default:
            d3dpp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
            break;
    }

    if (format.m_multisampleCount <= 1) {
        d3dpp.Flags = D3DPRESENTFLAG_LOCKABLE_BACKBUFFER;
        return;
    }

    d3dpp.MultiSampleType = static_cast<D3DMULTISAMPLE_TYPE>(format.m_multisampleCount);

    DWORD qualityLevels;

    if (FAILED(this->m_d3d->CheckDeviceMultiSampleType(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, d3dpp.BackBufferFormat, format.m_window, d3dpp.MultiSampleType, &qualityLevels)) || qualityLevels <= 1) {
        qualityLevels = 1;
    }

    d3dpp.MultiSampleQuality = static_cast<DWORD>((qualityLevels - 1) * format.m_multisampleQuality);
}

// VERIFY: f15cf58b manual
// OFFSET: 0x006A0840
static ATOM WindowClassCreate() {
    HINSTANCE instance = GetModuleHandleA(nullptr);

    WNDCLASSEXA windowClass;
    memset(&windowClass, 0, sizeof(windowClass));
    windowClass.cbSize = sizeof(windowClass);
    windowClass.style = CS_OWNDC;
    windowClass.lpfnWndProc = CGxDeviceD3d9Ex::WindowProcD3d;
    windowClass.hInstance = instance;
    windowClass.lpszClassName = "GxWindowClassD3d9Ex";
    windowClass.hIcon = static_cast<HICON>(LoadImageA(instance, "BlizzardIcon.ico", IMAGE_ICON, 0, 0, LR_DEFAULTSIZE));
    windowClass.hCursor = LoadCursorA(instance, "BlizzardCursor.cur");

    if (!windowClass.hCursor) {
        windowClass.hCursor = LoadCursorA(instance, IDC_ARROW);
    }

    return RegisterClassExA(&windowClass);
}

// VERIFY: b6762397 manual
// OFFSET: 0x006A08D0
int32_t CGxDeviceD3d9Ex::ICreateWindow(CGxFormat& format) {
    HINSTANCE instance = GetModuleHandleA(nullptr);
    DWORD style;

    if (!format.m_window) {
        style = WS_POPUP | WS_CLIPSIBLINGS | WS_CLIPCHILDREN | WS_SYSMENU;
    } else if (format.m_maximize == CGxFormat::Maximize_Screen) {
        style = WS_POPUP | WS_VISIBLE;
    } else if (format.m_maximize == CGxFormat::Maximize_Unknown_2) {
        style = WS_POPUP;
    } else {
        style = WS_OVERLAPPEDWINDOW | WS_CLIPSIBLINGS | WS_CLIPCHILDREN;
    }

    float aspectRatio = 0.0f;

    if (format.m_aspect) {
        int32_t width = format.m_size.x;

        if (width) {
            int32_t height = format.m_size.y;

            if (height) {
                aspectRatio = static_cast<float>(width) / height;
            }
        }
    }

    RECT clientRect;
    clientRect.right = format.m_size.x;
    clientRect.left = 0;
    clientRect.top = 0;
    clientRect.bottom = format.m_size.y;
    AdjustWindowRectEx(&clientRect, style, FALSE, 0);

    CGxDevice::s_clientAdjust.x = clientRect.right - format.m_size.x - clientRect.left;
    CGxDevice::s_clientAdjust.y = clientRect.bottom - format.m_size.y - clientRect.top;

    if (format.m_window) {
        if (format.m_maximize == CGxFormat::Maximize_Screen) {
            RECT screen;
            OsGameMonitorRect(&screen, false);
            format.m_pos.x = screen.left;
            format.m_pos.y = screen.top;
            format.m_size.x = screen.right - screen.left;
            format.m_size.y = screen.bottom - screen.top;
        } else {
            RECT windowRect;
            windowRect.left = 0;
            windowRect.top = 0;
            windowRect.right = format.m_size.x;
            windowRect.bottom = format.m_size.y;

            if (CGxDevice::AdjustWindowRectToWorkArea(aspectRatio, &CGxDevice::s_clientAdjust, &windowRect)) {
                format.m_pos.x = windowRect.left;
                format.m_pos.y = windowRect.top;
                format.m_size.x = windowRect.right - windowRect.left;
                format.m_size.y = windowRect.bottom - windowRect.top;
            } else {
                format.m_pos.x = 0;
                format.m_pos.y = 0;
            }
        }
    }

    int32_t width = format.m_size.x;
    int32_t height = format.m_size.y;

    if (!width) {
        width = CW_USEDEFAULT;
    }

    if (!height) {
        height = CW_USEDEFAULT;
    }

    if (format.m_window && format.m_maximize != CGxFormat::Maximize_Screen && format.m_size.x && format.m_size.y) {
        width += CGxDevice::s_clientAdjust.x;
        height += CGxDevice::s_clientAdjust.y;
    }

    this->m_hwnd = CreateWindowExA(WS_EX_APPWINDOW, "GxWindowClassD3d9Ex", CLIENT_NAME, style, format.m_pos.x, format.m_pos.y, width, height, nullptr, nullptr, instance, this);

    if (this->m_hwnd && format.m_maximize != CGxFormat::Maximize_Unknown_2) {
        ShowWindow(this->m_hwnd, SW_SHOWNORMAL);
    }

    return this->m_hwnd != nullptr;
}

// VERIFY: 3d3c5cfa manual
// OFFSET: 0x006A0B40
void CGxDeviceD3d9Ex::ISetCaps(const CGxFormat& format) {
    this->m_caps.m_numTmus = this->m_d3dCaps.MaxSimultaneousTextures >= 8 ? 8 : this->m_d3dCaps.MaxSimultaneousTextures;
    this->m_caps.m_pixelCenterOnEdge = 0;
    this->m_caps.m_texelCenterOnEdge = 1;

    uint32_t maxTextureSize = this->m_d3dCaps.MaxTextureWidth;
    this->m_caps.m_texMaxSize[GxTex_2d] = maxTextureSize >= 256 ? maxTextureSize : 256;
    this->m_caps.m_texMaxSize[GxTex_CubeMap] = maxTextureSize >= 256 ? maxTextureSize : 256;
    this->m_caps.m_texMaxSize[GxTex_Rectangle] = maxTextureSize >= 256 ? maxTextureSize : 256;
    this->m_caps.m_texMaxSize[GxTex_NonPow2] = maxTextureSize >= 256 ? maxTextureSize : 256;
    this->m_caps.m_maxIndex = this->m_d3dCaps.MaxVertexIndex;

    uint32_t filterCaps = this->m_d3dCaps.TextureFilterCaps;
    this->m_caps.m_texFilterTrilinear = (filterCaps & D3DPTFILTERCAPS_MIPFLINEAR) != 0;
    this->m_caps.m_texFilterAnisotropic = (filterCaps & (D3DPTFILTERCAPS_MINFANISOTROPIC | D3DPTFILTERCAPS_MAGFANISOTROPIC)) != 0;

    if (filterCaps & D3DPTFILTERCAPS_MINFANISOTROPIC) {
        s_filterModes[GxTex_Anisotropic][0] = D3DTEXF_ANISOTROPIC;
    }

    if (this->m_d3dCaps.TextureFilterCaps & D3DPTFILTERCAPS_MAGFANISOTROPIC) {
        s_filterModes[GxTex_Anisotropic][1] = D3DTEXF_ANISOTROPIC;
    }

    this->m_caps.m_maxTexAnisotropy = this->m_d3dCaps.MaxAnisotropy;

    if (this->m_caps.m_texFilterAnisotropic && this->m_d3dCaps.MaxAnisotropy < 2) {
        this->m_caps.m_texFilterAnisotropic = 0;
    }

    this->m_caps.m_depthBias = (this->m_d3dCaps.RasterCaps & D3DPRASTERCAPS_DEPTHBIAS) != 0;
    this->m_caps.m_numStreams = this->m_d3dCaps.MaxStreams;
    this->m_caps.m_streamOffset = this->m_d3dCaps.Caps2 & 0x1;

    for (uint32_t i = 0; i < GxShTargets_Last; i++) {
        this->m_caps.m_shaderTargets[i] = 0;
        this->m_caps.m_shaderConstants[i] = 0;
    }

    uint32_t pixelShaderVersion = this->m_d3dCaps.PixelShaderVersion;

    if (pixelShaderVersion >= D3DPS_VERSION(3, 0)) {
        this->m_caps.m_shaderTargets[GxSh_Pixel] = GxShPS_ps_3_0;
    } else if (pixelShaderVersion >= D3DPS_VERSION(2, 0)) {
        this->m_caps.m_shaderTargets[GxSh_Pixel] = GxShPS_ps_2_0;
    } else if (pixelShaderVersion >= D3DPS_VERSION(1, 4)) {
        this->m_caps.m_shaderTargets[GxSh_Pixel] = GxShPS_ps_1_4;
    } else if (pixelShaderVersion >= D3DPS_VERSION(1, 1)) {
        this->m_caps.m_shaderTargets[GxSh_Pixel] = GxShPS_ps_1_1;
    }

    if (this->m_caps.m_shaderTargets[GxSh_Pixel]) {
        uint32_t vertexShaderVersion = this->m_d3dCaps.VertexShaderVersion;

        if (vertexShaderVersion >= D3DVS_VERSION(3, 0)) {
            this->m_caps.m_shaderTargets[GxSh_Vertex] = GxShVS_vs_3_0;
        } else if (vertexShaderVersion >= D3DVS_VERSION(2, 0)) {
            this->m_caps.m_shaderTargets[GxSh_Vertex] = GxShVS_vs_2_0;
        } else if (vertexShaderVersion == D3DVS_VERSION(1, 1)) {
            this->m_caps.m_shaderTargets[GxSh_Vertex] = GxShVS_vs_1_1;
        }

        this->m_caps.m_shaderConstants[GxSh_Vertex] = this->m_d3dCaps.MaxVertexShaderConst;
    }

    if (format.m_fixedFunction[GxSh_Pixel] != -1 && format.m_fixedFunction[GxSh_Pixel] <= this->m_caps.m_shaderTargets[GxSh_Pixel]) {
        this->m_caps.m_shaderTargets[GxSh_Pixel] = format.m_fixedFunction[GxSh_Pixel];
    }

    if (format.m_fixedFunction[GxSh_Vertex] != -1 && format.m_fixedFunction[GxSh_Vertex] <= this->m_caps.m_shaderTargets[GxSh_Vertex]) {
        this->m_caps.m_shaderTargets[GxSh_Vertex] = format.m_fixedFunction[GxSh_Vertex];
    }

    if (this->m_caps.m_shaderTargets[GxSh_Pixel] == GxShPS_ps_3_0 && this->m_caps.m_shaderTargets[GxSh_Vertex] != GxShVS_vs_3_0) {
        this->m_caps.m_shaderTargets[GxSh_Pixel] = GxShPS_ps_2_0;
    }

    D3DDEVICE_CREATION_PARAMETERS creationParameters;
    this->m_d3dDevice->GetCreationParameters(&creationParameters);

    D3DADAPTER_IDENTIFIER9 identifier;
    this->m_d3d->GetAdapterIdentifier(creationParameters.AdapterOrdinal, 0, &identifier);

    if (identifier.VendorId == GX_PCI_VENDOR_NVIDIA && identifier.DeviceId - 0x300 <= 0xFF && this->m_caps.m_shaderConstants[GxSh_Vertex] > 192) {
        this->m_caps.m_shaderConstants[GxSh_Vertex] = 192;
    }

    for (uint32_t i = 0; i < GxTexFormats_Last; i++) {
        if (i) {
            this->m_caps.m_texFmt[i] = this->m_d3d->CheckDeviceFormat(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, this->m_devAdapterFormat, 0, D3DRTYPE_TEXTURE, s_GxTexFmtToD3dFmt[i]) == D3D_OK;
        } else {
            this->m_caps.m_texFmt[0] = 0;
        }
    }

    this->m_caps.m_generateMipMaps = (this->m_d3dCaps.Caps2 & D3DCAPS2_CANAUTOGENMIPMAP) != 0;

    if (this->m_caps.m_shaderTargets[GxSh_Vertex] <= GxShVS_vs_1_1) {
        s_gxAttribToD3dAttribType[GxVAT_UByte4] = D3DDECLTYPE_D3DCOLOR;
        s_gxAttribToD3dAttribType[GxVAT_UByte4N] = D3DDECLTYPE_D3DCOLOR;
    }

    this->m_caps.m_rttFormat[GxTex_Argb8888] = this->m_d3d->CheckDeviceFormat(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, this->m_devAdapterFormat, D3DUSAGE_RENDERTARGET, D3DRTYPE_TEXTURE, D3DFMT_A8R8G8B8) == D3D_OK;
    this->m_caps.m_rttFormat[GxTex_Rgb565] = this->m_d3d->CheckDeviceFormat(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, this->m_devAdapterFormat, D3DUSAGE_RENDERTARGET, D3DRTYPE_TEXTURE, D3DFMT_R5G6B5) == D3D_OK;
    this->m_caps.m_rttFormat[GxTex_Gr1616F] = this->m_d3d->CheckDeviceFormat(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, this->m_devAdapterFormat, D3DUSAGE_RENDERTARGET, D3DRTYPE_TEXTURE, D3DFMT_G16R16F) == D3D_OK;
    this->m_caps.m_rttFormat[GxTex_R32F] = this->m_d3d->CheckDeviceFormat(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, this->m_devAdapterFormat, D3DUSAGE_RENDERTARGET, D3DRTYPE_TEXTURE, D3DFMT_R32F) == D3D_OK;
    this->m_caps.m_rttFormat[GxTex_D24X8] = this->m_d3d->CheckDeviceFormat(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, this->m_devAdapterFormat, D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_TEXTURE, D3DFMT_D24X8) == D3D_OK;

    this->m_caps.m_colorWrite = (this->m_d3dCaps.PrimitiveMiscCaps & D3DPMISCCAPS_COLORWRITEENABLE) != 0;
    this->m_caps.m_hwCursor = this->m_d3dCaps.CursorCaps & D3DCURSORCAPS_COLOR;
    this->m_caps.m_maxClipPlanes = this->m_d3dCaps.MaxUserClipPlanes;

    uint32_t textureCaps = this->m_d3dCaps.TextureCaps;
    this->m_caps.m_texTarget[GxTex_2d] = 1;
    this->m_caps.m_texTarget[GxTex_CubeMap] = (textureCaps & D3DPTEXTURECAPS_CUBEMAP) != 0;
    this->m_caps.m_texTarget[GxTex_Rectangle] = 0;
    this->m_caps.m_texTarget[GxTex_NonPow2] = (textureCaps & D3DPTEXTURECAPS_NONPOW2CONDITIONAL) || !(textureCaps & D3DPTEXTURECAPS_POW2);
    this->m_caps.m_texNonPow2 = 1;

    if (this->m_caps.m_texTarget[GxTex_NonPow2]) {
        this->m_caps.m_texNonPow2 = (textureCaps & D3DPTEXTURECAPS_NONPOW2CONDITIONAL) != 0;

        if (identifier.VendorId == GX_PCI_VENDOR_NVIDIA) {
            this->m_caps.m_texNonPow2 = 0;
        }
    }

    LPDIRECT3DQUERY9 query = nullptr;
    this->m_caps.m_occlusionQuery = this->m_d3dDevice->CreateQuery(D3DQUERYTYPE_OCCLUSION, &query) == D3D_OK;

    if (query) {
        query->Release();
    }

    this->m_caps.m_pointParameters = this->m_d3dCaps.MaxPointSize > 1.0f;
    this->m_caps.m_pointScaleMax = this->m_d3dCaps.MaxPointSize;
    this->m_caps.m_pointSprite = this->m_d3dCaps.MaxPointSize > 1.0f;
    this->m_caps.m_blendFactor = (this->m_d3dCaps.SrcBlendCaps & D3DPBLENDCAPS_BLENDFACTOR) != 0;
    this->m_caps.m_shaderAlphaRef = 1;
    this->m_caps.unused_0114[1] = 0;
    this->m_caps.unused_0114[0] = 0;
    this->m_caps.unused_0114[2] = 0;
    this->m_caps.unused_0114[3] = 0;
    this->m_caps.unused_0114[4] = 0;
    this->m_caps.unk_0134 = this->m_caps.m_shaderTargets[GxSh_Pixel] != GxShPS_ps_3_0;
    this->m_caps.unk_0138 = this->m_caps.m_shaderTargets[GxSh_Pixel] != GxShPS_ps_3_0;
}

static void FullscreenDisplayMode(const D3DPRESENT_PARAMETERS& d3dpp, D3DDISPLAYMODEEX& mode) {
    memset(&mode, 0, sizeof(mode));
    mode.Size = sizeof(mode);
    mode.Width = d3dpp.BackBufferWidth;
    mode.Height = d3dpp.BackBufferHeight;
    mode.RefreshRate = d3dpp.FullScreen_RefreshRateInHz;
    mode.Format = d3dpp.BackBufferFormat;
    mode.ScanLineOrdering = D3DSCANLINEORDERING_PROGRESSIVE;
}

HRESULT CGxDeviceD3d9Ex::IResetDevice(D3DPRESENT_PARAMETERS& d3dpp) {
    if (!this->m_d3dDeviceEx) {
        return this->m_d3dDevice->Reset(&d3dpp);
    }

    D3DDISPLAYMODEEX fullscreenMode;
    FullscreenDisplayMode(d3dpp, fullscreenMode);

    HRESULT result = this->m_d3dDeviceEx->ResetEx(&d3dpp, d3dpp.Windowed ? nullptr : &fullscreenMode);

    if (SUCCEEDED(result)) {
        this->ISetFrameLatency(this->m_format.m_fixLag);
        this->m_resetLosesResources = 0;
    }

    return result;
}

int32_t CGxDeviceD3d9Ex::IDeviceCanReset() {
    if (!this->m_d3dDeviceEx) {
        return this->m_d3dDevice->TestCooperativeLevel() == D3DERR_DEVICENOTRESET;
    }

    HRESULT state = this->m_d3dDeviceEx->CheckDeviceState(this->m_hwnd);

    if (state == D3DERR_DEVICEHUNG) {
        this->m_resetLosesResources = 1;
    }

    return state == S_OK || state == S_PRESENT_MODE_CHANGED || state == D3DERR_DEVICEHUNG;
}

void CGxDeviceD3d9Ex::ISetFrameLatency(bool fixLag) {
    if (this->m_d3dDeviceEx) {
        this->m_d3dDeviceEx->SetMaximumFrameLatency(fixLag ? 1 : 0);
    }
}

// VERIFY: 5091454f manual
// OFFSET: 0x006A1080
int32_t CGxDeviceD3d9Ex::ICreateD3dDevice(const CGxFormat& format) {
    if (NvAPI_Initialize() == NVAPI_OK) {
        this->m_d3dStereoEnabled = 0;
        this->m_d3dNVAPI = 1;

        NvU8 stereoEnabled;

        switch (NvAPI_Stereo_IsEnabled(&stereoEnabled)) {
            case NVAPI_NOT_SUPPORTED:
                CGxDevice::Log("No stereoscopic device present.");
                break;

            case NVAPI_NO_IMPLEMENTATION:
                CGxDevice::Log("No stereoscopic driver present.");
                break;

            case NVAPI_OK:
                this->m_d3dStereoRestore = this->m_d3dStereoEnabled;
                this->m_caps.m_stereoAvailable = 1;

                if (format.m_stereoEnabled) {
                    if (!stereoEnabled) {
                        NvAPI_Status status = NvAPI_Stereo_Enable();

                        if (status != NVAPI_OK) {
                            NvAPI_ShortString message;
                            NvAPI_GetErrorMessage(status, message);
                            CGxDevice::Log("Failed to enable stereoscopic mode: %s", message);
                        }
                    }
                } else if (stereoEnabled) {
                    NvAPI_Stereo_Disable();
                }

                break;

            default:
                break;
        }
    }

    bool hwTnL = format.m_hwTnL;

    if (hwTnL && !(this->m_d3dCaps.DevCaps & D3DDEVCAPS_HWTRANSFORMANDLIGHT)) {
        hwTnL = false;
    }

    this->m_d3dIsHwDevice = hwTnL;

    D3DPRESENT_PARAMETERS d3dpp;
    this->ISetPresentParms(d3dpp, format);

    DWORD behaviorFlags = hwTnL ? D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_PUREDEVICE | D3DCREATE_FPU_PRESERVE : D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE;
    HRESULT result;

    if (this->m_d3dEx) {
        D3DDISPLAYMODEEX fullscreenMode;
        FullscreenDisplayMode(d3dpp, fullscreenMode);
        result = this->m_d3dEx->CreateDeviceEx(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, this->m_hwnd, behaviorFlags, &d3dpp, d3dpp.Windowed ? nullptr : &fullscreenMode, &this->m_d3dDeviceEx);
        this->m_d3dDevice = SUCCEEDED(result) ? this->m_d3dDeviceEx : nullptr;
    } else {
        result = this->m_d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, this->m_hwnd, behaviorFlags, &d3dpp, &this->m_d3dDevice);
    }

    if (FAILED(result)) {
        this->m_d3dDevice = nullptr;
        this->m_d3dDeviceEx = nullptr;
        return 0;
    }

    this->ISetFrameLatency(format.m_fixLag);

    uint64_t textureBudget = static_cast<uint64_t>(this->m_d3dDevice->GetAvailableTextureMem()) * 3 / 4;
    this->m_texMemBudget = static_cast<uint32_t>(textureBudget < 0x80000000ull ? textureBudget : 0x80000000ull);
    this->TexSetCacheSize(this->m_texCacheSize);

    if (this->m_d3dNVAPI) {
        NvU8 stereoEnabled = 0;

        if (NvAPI_Stereo_IsEnabled(&stereoEnabled) == NVAPI_OK && stereoEnabled) {
            NvAPI_Stereo_CreateConfigurationProfileRegistryKey(NVAPI_STEREO_DEFAULT_REGISTRY_PROFILE);
            NvAPI_Stereo_CreateHandleFromIUnknown(this->m_d3dDevice, reinterpret_cast<StereoHandle*>(&this->m_d3dStereoHandle));

            if (this->m_d3dStereoHandle) {
                this->m_d3dStereoEnabled = 1;
                this->m_d3dStereoDirty = 1;
            }
        }
    }

    this->m_devAdapterFormat = d3dpp.BackBufferFormat;
    this->m_context = 1;
    this->m_devDepthFormat = d3dpp.AutoDepthStencilFormat;

    this->ISetCaps(format);
    this->Log(this->m_caps);
    CGxDevice::Log("\tD3D9Ex: %d", this->m_d3dDeviceEx != nullptr);
    CGxDevice::Log("\ttexture budget: %u MB", this->m_texMemBudget >> 20);
    CGxDevice::Log("\tNVAPI: %d", this->m_d3dNVAPI);
    CGxDevice::Log("\tstereoHandle: %x", this->m_d3dStereoHandle);

    this->IStateSetD3DDefaults();
    this->DeviceSetGamma(this->m_gammaRamp);
    this->ICursorCreate(format);

    g_theGxDevicePtr->ShaderCreate(CGxDevice::s_uiVertexShader, GxSh_Vertex, "Shaders\\Vertex", "UI", 2);
    g_theGxDevicePtr->ShaderCreate(&CGxDevice::s_uiPixelShader, GxSh_Pixel, "Shaders\\Pixel", "UI", 1);

    return 1;
}

// VERIFY: 22679807 manual
// OFFSET: 0x006A1CE0
void CGxDeviceD3d9Ex::IReleaseD3dResources(int32_t freeTextures) {
    // HoT: the profiler timestamp queries go away with the other device resources.
    HoT::Profiler::OnDeviceLost();
    this->ITexForceRecreation(freeTextures);
    this->IReleaseD3dShaders(freeTextures);
    this->IReleaseD3dPools(freeTextures);
    memset(this->m_deviceStates, 0xFF, sizeof(this->m_deviceStates));

    if (this->m_defColorSurface) {
        this->m_defColorSurface->Release();
        this->m_defColorSurface = nullptr;
    }

    if (this->m_defDepthSurface) {
        this->m_defDepthSurface->Release();
        this->m_defDepthSurface = nullptr;
    }

    // HoT: the INTZ scene depth is a default pool texture, Reset fails while it lives.
    GxD3dSceneDepth::Release(this->m_sceneDepth);

    if (this->m_defDepthStencilSurface) {
        this->m_defDepthStencilSurface->Release();
        this->m_defDepthStencilSurface = nullptr;
    }

    // Texture target surfaces hold a ref on their default pool texture, which makes Reset fail
    for (uint32_t i = 0; i < 2; i++) {
        CGxDevice::TextureTarget& target = this->m_textureTarget[i];

        if (target.m_apiSpecific) {
            static_cast<LPDIRECT3DSURFACE9>(target.m_apiSpecific)->Release();
            target.m_apiSpecific = nullptr;
        }

        target.m_texture = nullptr;
        target.m_plane = 0;
    }

    this->m_curWindowRect = this->m_defWindowRect;

    if (this->m_surface3B44) {
        this->m_surface3B44->Release();
        this->m_surface3B44 = nullptr;
    }

    if (this->m_eventQuery) {
        this->m_eventQuery->Release();
        this->m_eventQuery = nullptr;
    }

    this->IReleaseD3dQueries();

    if (this->m_d3dDevice) {
        this->m_d3dDevice->ShowCursor(FALSE);
    }
}

// VERIFY: a1ea9d5f manual
// OFFSET: 0x006A1DC0
int32_t CGxDeviceD3d9Ex::DeviceWM(EGxWM wm, uintptr_t param1, uintptr_t param2) {
    switch (wm) {
        case GxWM_Size:
            if (param2 == Gx_SizeMinimized || param2 == Gx_SizeMaxHide) {
                this->m_windowVisible = 0;
                break;
            }

            this->m_windowVisible = 1;
            this->DeviceSetDefWindow(*reinterpret_cast<const CRect*>(param1));

            if (this->m_d3dDevice && this->m_context) {
                this->IReleaseD3dResources(0);

                D3DPRESENT_PARAMETERS d3dpp;
                this->ISetPresentParms(d3dpp, this->m_format);

                if (SUCCEEDED(this->IResetDevice(d3dpp))) {
                    this->IStateSetD3DDefaults();
                    this->ISetWindowFocus(1);
                    this->m_context = 1;
                    this->m_intF5C = 0;
                    this->NotifyOnDeviceRestored();
                    this->m_viewportDirty = 1;
                    break;
                }

                this->m_context = 0;
            }

            this->m_viewportDirty = 1;
            break;

        case GxWM_DisplayChange:
            if (this->m_windowVisible) {
                this->DeviceSetDefWindow(*reinterpret_cast<const CRect*>(param1));
                this->m_viewportDirty = 1;
            }

            break;

        case GxWM_Destroy:
        case GxWM_KillFocus:
            this->m_windowFocus = 0;
            break;

        case GxWM_SetFocus:
            this->ISetWindowFocus(1);
            break;

        default:
            break;
    }

    return 0;
}

// VERIFY: 0945f992 auto
// OFFSET: 0x006A1F40
void CGxDeviceD3d9Ex::IDestroyD3d() {
    for (uint32_t i = 0; i < 2; i++) {
        if (CGxDevice::s_uiVertexShader[i]) {
            g_theGxDevicePtr->ShaderDestroy(CGxDevice::s_uiVertexShader[i]);
        }
    }

    if (CGxDevice::s_uiPixelShader) {
        g_theGxDevicePtr->ShaderDestroy(CGxDevice::s_uiPixelShader);
    }

    this->ICursorDestroy();
    this->IReleaseD3dResources(1);
    this->IReleaseD3dVertexDecl();

    if (this->m_eventQuery) {
        this->m_eventQuery->Release();
        this->m_eventQuery = nullptr;
    }

    if (this->m_d3dStereoHandle) {
        NvAPI_Stereo_DestroyHandle(static_cast<StereoHandle>(this->m_d3dStereoHandle));
        this->m_d3dStereoHandle = nullptr;
    }

    if (this->m_d3dDevice) {
        this->m_d3dDevice->Release();
        this->m_d3dDevice = nullptr;
    }

    this->m_d3dDeviceEx = nullptr;

    if (this->m_d3dNVAPI) {
        NvU8 stereoEnabled;

        if (NvAPI_Stereo_IsEnabled(&stereoEnabled) == NVAPI_OK) {
            if (this->m_d3dStereoRestore) {
                if (!stereoEnabled) {
                    NvAPI_Stereo_Enable();
                }
            } else if (stereoEnabled) {
                NvAPI_Stereo_Disable();
            }
        }
    }
}

// VERIFY: c0f434b6 manual
// OFFSET: 0x006A2040
int32_t CGxDeviceD3d9Ex::DeviceSetFormat(const CGxFormat& format) {
    CGxDevice::Log("CGxDeviceD3d9Ex::DeviceSetFormat():");
    this->Log(format);

    if (this->m_hwnd) {
        ShowWindow(this->m_hwnd, SW_HIDE);
    }

    this->IDestroyD3d();

    if (this->m_hwnd) {
        DestroyWindow(this->m_hwnd);
    }

    this->m_hwnd = nullptr;
    this->m_format = format;

    CGxFormat createFormat = format;

    if (this->ICreateWindow(createFormat) && this->ICreateD3dDevice(createFormat) && CGxDevice::DeviceSetFormat(createFormat)) {
        this->ISetWindowFocus(1);
        return 1;
    }

    CGxDevice::Log("CGxDeviceD3d9Ex::DeviceSetFormat(): unable to set format!");
    this->IDestroyD3d();

    if (this->m_hwnd) {
        DestroyWindow(this->m_hwnd);
    }

    this->m_hwnd = nullptr;

    return 0;
}

// VERIFY: f32b796e manual
// OFFSET: 0x006A2160
void CGxDeviceD3d9Ex::DeviceDestroy() {
    CGxDevice::DeviceDestroy();

    if (this->m_hwnd && this->m_ownhwnd) {
        DestroyWindow(this->m_hwnd);
        this->m_hwnd = nullptr;
    }

    if (this->m_hwndClass) {
        UnregisterClassA(reinterpret_cast<const char*>(static_cast<uintptr_t>(this->m_hwndClass)), GetModuleHandleA(nullptr));
        this->m_hwndClass = 0;
    }

    this->IDestroyD3d();

    if (this->m_d3d) {
        this->m_d3d->Release();
        this->m_d3d = nullptr;
    }

    this->m_d3dEx = nullptr;

    if (this->m_d3dLib) {
        FreeLibrary(this->m_d3dLib);
        this->m_d3dLib = nullptr;
    }
}

// VERIFY: 1417060c manual
// OFFSET: 0x006A21F0
int32_t CGxDeviceD3d9Ex::ICreateD3d() {
    if (CGxDeviceD3d9Ex::ILoadD3dLib(this->m_d3dLib, this->m_d3d, this->m_d3dEx) && SUCCEEDED(this->m_d3d->GetDeviceCaps(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, &this->m_d3dCaps))) {
        if (this->m_desktopDisplayMode.Format) {
            return 1;
        }

        D3DDISPLAYMODE displayMode;

        if (SUCCEEDED(this->m_d3d->GetAdapterDisplayMode(D3DADAPTER_DEFAULT, &displayMode))) {
            this->m_desktopDisplayMode = displayMode;
            return 1;
        }
    }

    this->IDestroyD3d();
    CGxDeviceD3d9Ex::IUnloadD3dLib(this->m_d3dLib, this->m_d3d);
    this->m_d3dEx = nullptr;

    return 0;
}

// VERIFY: fedd4601 auto
// OFFSET: 0x006A22C0
int32_t CGxDeviceD3d9Ex::DeviceCreate(GxWindowProc windowProc, const CGxFormat& format) {
    this->m_ownhwnd = 1;

    HDC dc = GetDC(nullptr);

    if (GetDeviceGammaRamp(dc, &this->m_systemGammaRamp) && &this->m_gammaRamp != &this->m_systemGammaRamp) {
        this->m_gammaRamp = this->m_systemGammaRamp;
    }

    ReleaseDC(nullptr, dc);

    this->m_hwndClass = WindowClassCreate();

    if (!this->m_hwndClass) {
        char* error = OsGetLastErrorStr();
        CGxDevice::Log("CGxDeviceD3d9Ex::DeviceCreate(): WindowClassCreate() failed: %s", error);
        OsFreeLastErrorStr(error);
        this->DeviceDestroy();
        return 0;
    }

    if (this->ICreateD3d() && CGxDevice::DeviceCreate(windowProc, format)) {
        return 1;
    }

    this->DeviceDestroy();
    return 0;
}

// VERIFY: 7098d1f1 auto
// OFFSET: 0x006A23A0
int32_t CGxDeviceD3d9Ex::DeviceCreate(void* window, const CGxFormat& format) {
    this->m_ownhwnd = 0;
    CGxDevice::DeviceCreate(window, format);
    this->m_hwnd = static_cast<HWND>(window);

    if (this->ICreateD3d() && this->ICreateD3dDevice(format) && CGxDevice::DeviceCreate(window, format)) {
        return 1;
    }

    this->DeviceDestroy();
    return 0;
}

// VERIFY: 9fb1b9ea manual
// OFFSET: 0x006A1690
void CGxDeviceD3d9Ex::IReleaseD3dQueries() {
    for (CGxQuery* query = this->m_queryList.Head(); query; query = this->m_queryList.Next(query)) {
        if (query->m_apiSpecific) {
            static_cast<LPDIRECT3DQUERY9>(query->m_apiSpecific)->Release();
        }

        query->m_apiSpecific = nullptr;
    }
}

// VERIFY: a6f1ff7d manual
// OFFSET: 0x006A1C60
void CGxDeviceD3d9Ex::IReleaseD3dPools(int32_t freePools) {
    for (CGxPool* pool = this->m_poolList.Head(); pool; pool = this->m_poolList.Next(pool)) {
        if (freePools || pool->m_usage == GxPoolUsage_Stream || pool->m_usage == GxPoolUsage_Dynamic) {
            this->IReleaseD3dPool(pool);
        }
    }
}

// VERIFY: c101b583 manual
// OFFSET: 0x006A6B20
void CGxDeviceD3d9Ex::TexDestroy(CGxTex* texId) {
    HoT::Profiler::Count(HoT::Profiler::Counter::TexDestroys);
    texId->m_link2.Unlink();

    if (texId->m_apiSpecificData2) {
        delete[] static_cast<uint8_t*>(texId->m_apiSpecificData2);
        texId->m_apiSpecificData2 = nullptr;
    }

    if (texId->m_apiSpecificData) {
        if (!texId->m_flags.m_renderTarget) {
            this->m_texDestroyList.LinkToTail(texId);
            return;
        }

        this->ITexReleaseD3dTexture(texId);
    }

    CGxDevice::TexDestroy(texId);
}

// VERIFY: c1328935 manual
// OFFSET: 0x006A7070
void CGxDeviceD3d9Ex::ITexCreate(CGxTex* texId) {
    uint32_t width;
    uint32_t height;
    uint32_t baseMip;
    uint32_t mipCount;
    this->ITexWHDStartEnd(texId, width, height, baseMip, mipCount);

    texId->m_format = s_GxTexFormatToUse[texId->m_format];

    if (!texId->m_apiSpecificData) {
        this->ITexAcquire(texId);
    }

    if (texId->m_apiSpecificData) {
        texId->m_needsCreation = 0;
    }
}

// VERIFY: e38a6880 manual
// OFFSET: 0x006A7100
void CGxDeviceD3d9Ex::ITexMarkAsUpdated(CGxTex* texId) {
    if (!texId->m_needsUpdate || !this->m_context) {
        return;
    }

    if (texId->m_needsCreation || (!texId->m_apiSpecificData && !texId->m_apiSpecificData2)) {
        this->ITexCreate(texId);
    }

    if (!texId->m_needsCreation && (texId->m_apiSpecificData || texId->m_apiSpecificData2)) {
        if (texId->m_userFunc) {
            this->ITexUpload(texId);
        }

        CGxDevice::ITexMarkAsUpdated(texId);
    }
}

// VERIFY: b1734758 auto
// OFFSET: 0x006A73E0
void CGxDeviceD3d9Ex::ISceneBegin() {
    if (!this->m_context) {
        if (this->IDeviceCanReset()) {
            this->IReleaseD3dResources(0);

            D3DPRESENT_PARAMETERS d3dpp;
            this->ISetPresentParms(d3dpp, this->m_format);

            if (SUCCEEDED(this->IResetDevice(d3dpp))) {
                this->m_context = 1;
                this->IStateSetD3DDefaults();
                this->ISetWindowFocus(1);
                this->m_intF5C = 0;
                this->m_d3dStereoDirty = 1;
                this->NotifyOnDeviceRestored();
            }
        }

        return;
    }

    this->ShaderConstantsClear();

    if (this->m_d3dDevice->BeginScene() == D3D_OK) {
        this->m_inScene = 1;
    }
}

// VERIFY: 7954dea7 auto
// OFFSET: 0x006A7610
void CGxDeviceD3d9Ex::ScenePresent() {
    if (this->m_context) {
        int32_t scrShotClick = this->m_scrShotClick;

        CGxDevice::ScenePresent();
        this->ISceneEnd();
        this->ICursorDraw();

        if (this->m_format.m_fixLag && !this->m_d3dDeviceEx) {
            HoT::Profiler::Scope profilerScope(HoT::Profiler::Zone::GpuSync);

            if (this->m_eventQuery) {
                this->m_eventQuery->Issue(D3DISSUE_END);

                while (this->m_eventQuery->GetData(nullptr, 0, D3DGETDATA_FLUSH) == S_FALSE) {
                    OsSleep(0);
                }
            } else {
                LPDIRECT3DSURFACE9 backBuffer;

                if (SUCCEEDED(this->m_d3dDevice->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &backBuffer))) {
                    D3DSURFACE_DESC desc;
                    backBuffer->GetDesc(&desc);

                    D3DLOCKED_RECT lockedRect;

                    if (SUCCEEDED(backBuffer->LockRect(&lockedRect, nullptr, D3DLOCK_READONLY))) {
                        backBuffer->UnlockRect();
                    }

                    backBuffer->Release();
                }
            }
        }

        if (scrShotClick) {
            this->DeviceScreenShot();
        }

        HoT::Profiler::OnPresentBegin();

        {
            HoT::Profiler::Scope profilerScope(HoT::Profiler::Zone::FpsCap);
            this->WaitForFPSCap();
        }

        {
            HoT::Profiler::Scope profilerScope(HoT::Profiler::Zone::Swap);
            HRESULT result = this->m_d3dDeviceEx ? this->m_d3dDeviceEx->PresentEx(nullptr, nullptr, nullptr, nullptr, 0) : this->m_d3dDevice->Present(nullptr, nullptr, nullptr, nullptr);

            if (FAILED(result) || result == S_PRESENT_MODE_CHANGED) {
                this->m_context = 0;
            }
        }

        HoT::Profiler::OnPresentEnd();

        this->m_stagingFrame++;
        this->ITexTrimStaging(0);

        if (this->m_d3dStereoHandle && this->m_d3dStereoDirty) {
            this->m_d3dStereoDirty = 0;

            NvAPI_Status status = NvAPI_Stereo_SetConvergence(static_cast<StereoHandle>(this->m_d3dStereoHandle), this->m_d3dStereoConvergence);
            CGxDevice::Log("NvAPI_Stereo_SetConvergence: status=%d convergence=%g", status, this->m_d3dStereoConvergence);

            status = NvAPI_Stereo_SetSeparation(static_cast<StereoHandle>(this->m_d3dStereoHandle), this->m_d3dStereoSeparation);
            CGxDevice::Log("NvAPI_Stereo_SetSeparation: status=%d separation=%g", status, this->m_d3dStereoSeparation);
        }
    }

    this->ISceneBegin();
}

// VERIFY: 8cf389a5 manual
// OFFSET: 0x006A77C0
void CGxDeviceD3d9Ex::Draw(CGxBatch* batch, int32_t count) {
    if (!this->m_context || this->m_intF5C) {
        return;
    }

    {
        HoT::Profiler::Scope profilerScope(HoT::Profiler::Zone::StateSync);
        HoT::Profiler::Count(HoT::Profiler::Counter::StateSyncs);
        this->IStateSync();
    }

    if (HoT::Profiler::g_enabled) {
        uint32_t instances = (count && this->m_primInstanceCount && this->m_d3dInstanceStreams) ? this->m_primInstanceCount : 1;
        uint32_t verts = (count ? batch->m_maxIndex - batch->m_minIndex + 1 : batch->m_count) * instances;
        HoT::Profiler::OnDraw(this->PrimCalcCount(batch->m_primType, batch->m_count) * instances, verts, count != 0, static_cast<CGxShader*>(this->m_hwRenderStates[GxRs_VertexShader].m_data.p), static_cast<CGxShader*>(this->m_hwRenderStates[GxRs_PixelShader].m_data.p));
    }

    uint32_t baseVertexIndex = 0;

    if (!this->m_caps.m_streamOffset) {
        baseVertexIndex = this->m_primVertexFormatBuf[0]->m_index / this->m_primVertexFormatBuf[0]->m_itemSize;
    }

    HoT::Profiler::Scope submitScope(HoT::Profiler::Zone::GxDrawSubmit);

    if (count) {
        uint32_t primCount = this->PrimCalcCount(batch->m_primType, batch->m_count);
        uint32_t instanceStreams = this->m_primInstanceCount ? this->m_d3dInstanceStreams : 0;

        if (instanceStreams) {
            for (uint32_t stream = 0; stream < this->m_d3dStreamCount; stream++) {
                this->m_d3dDevice->SetStreamSourceFreq(stream, (instanceStreams & (1 << stream)) ? (D3DSTREAMSOURCE_INSTANCEDATA | 1) : (D3DSTREAMSOURCE_INDEXEDDATA | this->m_primInstanceCount));
            }
        }

        this->m_d3dDevice->DrawIndexedPrimitive(s_primitiveConversion[batch->m_primType], baseVertexIndex, batch->m_minIndex, batch->m_maxIndex - batch->m_minIndex + 1, batch->m_start + (this->m_primIndexBuf->m_index >> (this->m_primIndexBuf->m_itemSize == sizeof(uint32_t) ? 2 : 1)), primCount);

        if (instanceStreams) {
            for (uint32_t stream = 0; stream < this->m_d3dStreamCount; stream++) {
                this->m_d3dDevice->SetStreamSourceFreq(stream, 1);
            }
        }
    } else {
        uint32_t primCount = this->PrimCalcCount(batch->m_primType, batch->m_count);
        this->m_d3dDevice->DrawPrimitive(s_primitiveConversion[batch->m_primType], baseVertexIndex, primCount);
    }
}

// VERIFY: 27cec45a auto
// OFFSET: 0x006A7A00
void CGxDeviceD3d9Ex::IStateSetD3DDefaults() {
    this->m_d3dDevice->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
    this->m_d3dDevice->SetRenderState(D3DRS_LOCALVIEWER, TRUE);
    this->m_d3dDevice->SetRenderState(D3DRS_ALPHAFUNC, D3DCMP_GREATEREQUAL);
    this->m_d3dDevice->SetRenderState(D3DRS_FOGVERTEXMODE, D3DFOG_LINEAR);
    this->m_d3dDevice->SetRenderState(D3DRS_FOGDENSITY, 0);

    for (uint32_t i = 0; i < 16; i++) {
        this->m_d3dDevice->SetSamplerState(i, D3DSAMP_ADDRESSW, D3DTADDRESS_CLAMP);
    }

    this->IRsForceUpdate();
    this->IRsSync(0);

    this->m_primVertexDirty = 0xFFFFFFFF;
    this->m_primIndexDirty = 0;
    this->m_d3dDevice->SetIndices(nullptr);
    this->m_d3dCurrentVertexDecl = nullptr;
    this->m_d3dCurrentIndexBuf = nullptr;

    for (uint32_t i = 0; i < 8; i++) {
        this->m_d3dVertexStreamBuf[i] = nullptr;
        this->m_d3dVertexStreamOfs[i] = 0xFFFFFFFF;
        this->m_d3dVertexStreamStride[i] = 0xFFFFFFFF;
    }

    this->m_d3dDevice->GetRenderTarget(0, &this->m_defColorSurface);
    this->m_d3dDevice->GetDepthStencilSurface(&this->m_defDepthSurface);
    // HoT: the window depth buffer becomes an INTZ texture where the driver has it and the window is not multisampled.
    GxD3dSceneDepth::Create(this->m_sceneDepth, this->m_d3d, this->m_d3dDevice, this->m_devAdapterFormat, this->m_defDepthSurface);
    this->InitLights();
    this->m_ambientOnlyMode = 0;

    if (!this->m_eventQuery) {
        this->m_d3dDevice->CreateQuery(D3DQUERYTYPE_EVENT, &this->m_eventQuery);
    }

    this->ISceneBegin();
}

// VERIFY: a5b172f9 auto
// OFFSET: 0x006A5680
void CGxDeviceD3d9Ex::IReleaseD3dVertexDecl() {
    for (uint32_t i = 0; i < GxVertexBufferFormats_Last; i++) {
        if (this->m_d3dVertexDecl[i]) {
            this->m_d3dVertexDecl[i]->Release();
            this->m_d3dVertexDecl[i] = nullptr;
        }
    }

    for (uint32_t i = 0; i < this->m_gxVertexDecl.Count(); i++) {
        this->m_gxVertexDecl[i].m_d3dDecl->Release();
    }

    this->m_gxVertexDecl.m_count = 0;
}

// VERIFY: 80ceae5e manual
// OFFSET: 0x006A5E40
void CGxDeviceD3d9Ex::IReleaseD3dShaders(int32_t freeShaders) {
    if (!freeShaders) {
        return;
    }

    TSHashTable<CGxShader, HASHKEY_STRI>& pixelShaders = this->m_shaderList[GxSh_Pixel];

    for (CGxShader* shader = pixelShaders.m_fulllist.Head(); shader; shader = pixelShaders.m_fulllist.Next(shader)) {
        if (shader->m_apiSpecific) {
            static_cast<LPDIRECT3DPIXELSHADER9>(shader->m_apiSpecific)->Release();
            shader->m_apiSpecific = nullptr;
            shader->m_loaded = 0;
        }
    }

    TSHashTable<CGxShader, HASHKEY_STRI>& vertexShaders = this->m_shaderList[GxSh_Vertex];

    for (CGxShader* shader = vertexShaders.m_fulllist.Head(); shader; shader = vertexShaders.m_fulllist.Next(shader)) {
        if (shader->m_apiSpecific) {
            static_cast<LPDIRECT3DVERTEXSHADER9>(shader->m_apiSpecific)->Release();
            shader->m_apiSpecific = nullptr;
            shader->m_loaded = 0;
        }
    }
}

// VERIFY: 07a0db71 auto
// OFFSET: 0x006A74B0
void CGxDeviceD3d9Ex::SceneClear(uint32_t mask, CImVector color) {
    if (!this->m_context) {
        return;
    }

    HoT::Profiler::Count(HoT::Profiler::Counter::Clears);

    DWORD flags = (mask & GxBufferBit_Color) != 0;

    if (mask & GxBufferBit_Depth) {
        flags |= D3DCLEAR_ZBUFFER;
    }

    if (this->m_viewportDirty) {
        this->IXformSetViewport();
    }

    this->m_d3dDevice->Clear(0, nullptr, flags, D3DCOLOR_ARGB(color.a, color.r, color.g, color.b), 1.0f, 0);
}

// VERIFY: 9fc135cb auto
// OFFSET: 0x0069FE60
void CGxDeviceD3d9Ex::DeviceSetBaseMipLevel(uint32_t level) {
    this->ITexForceRecreation(1);
    CGxDevice::DeviceSetBaseMipLevel(level);
}

// VERIFY: 2cfe16f9 manual
// OFFSET: 0x006A0360
LRESULT CALLBACK CGxDeviceD3d9Ex::WindowProcD3d(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    CGxDeviceD3d9Ex* device = reinterpret_cast<CGxDeviceD3d9Ex*>(GetWindowLongPtrA(hwnd, GWLP_USERDATA));

    switch (message) {
        case WM_CREATE:
            SetWindowLongPtrA(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTA*>(lparam)->lpCreateParams));
            return 0;

        case WM_DESTROY:
            device->DeviceWM(GxWM_Destroy, 0, 0);
            return 0;

        case WM_SIZE: {
            CRect rect;
            rect.minY = 0.0f;
            rect.minX = 0.0f;
            rect.maxY = HIWORD(lparam);
            rect.maxX = LOWORD(lparam);

            uint32_t resizeType = 0;

            if (wparam == SIZE_MINIMIZED) {
                resizeType = Gx_SizeMinimized;
            } else if (wparam == SIZE_MAXHIDE) {
                resizeType = Gx_SizeMaxHide;
            }

            device->DeviceWM(GxWM_Size, reinterpret_cast<uintptr_t>(&rect), resizeType);
            break;
        }

        case WM_ACTIVATE:
            if (LOWORD(wparam) == WA_INACTIVE) {
                if (!device->IDevIsWindowed()) {
                    CRect rect;
                    rect.minY = 0.0f;
                    rect.minX = 0.0f;
                    rect.maxY = 0.0f;
                    rect.maxX = 0.0f;
                    device->DeviceWM(GxWM_Size, reinterpret_cast<uintptr_t>(&rect), Gx_SizeMinimized);
                }
            } else if (LOWORD(wparam) == WA_ACTIVE && !device->IDevIsWindowed()) {
                CRect rect;
                rect.minY = 0.0f;
                rect.minX = 0.0f;
                rect.maxY = 0.0f;
                rect.maxX = 0.0f;
                GxCapsWindowSizeInScreenCoords(rect);
                device->DeviceWM(GxWM_Size, reinterpret_cast<uintptr_t>(&rect), 3);
            }

            break;

        case WM_SETFOCUS:
            device->DeviceWM(GxWM_SetFocus, 0, 0);
            return 0;

        case WM_KILLFOCUS:
            device->DeviceWM(GxWM_KillFocus, 0, 0);
            return 0;

        case WM_PAINT: {
            PAINTSTRUCT paint;
            BeginPaint(hwnd, &paint);
            EndPaint(hwnd, &paint);
            return 0;
        }

        case WM_ERASEBKGND:
            return 0;

        case WM_SETCURSOR:
            if (!device) {
                return DefWindowProcA(hwnd, message, wparam, lparam);
            }

            if (device->m_d3dDevice && LOWORD(lparam) == HTCLIENT) {
                SetCursor(nullptr);
                device->m_d3dDevice->ShowCursor(device->m_cursorVisible && device->m_hwCursor);
                return 1;
            }

            break;

        case WM_DISPLAYCHANGE:
            if (!device->IDevIsWindowed()) {
                CRect rect;
                rect.minY = 0.0f;
                rect.minX = 0.0f;
                rect.maxY = HIWORD(lparam);
                rect.maxX = LOWORD(lparam);
                device->DeviceWM(GxWM_DisplayChange, reinterpret_cast<uintptr_t>(&rect), 0);
            }

            break;

        case WM_SYSCOMMAND:
            if (wparam == SC_SCREENSAVE || wparam == SC_MONITORPOWER) {
                return 0;
            }

            break;

        case WM_SIZING: {
            RECT* sizingRect = reinterpret_cast<RECT*>(lparam);

            CiRect rect;
            rect.minX = sizingRect->left;
            rect.minY = sizingRect->top;
            rect.maxX = sizingRect->right;
            rect.maxY = sizingRect->bottom;

            if (rect.maxX - rect.minX <= 0 || rect.maxY - rect.minY <= 0) {
                return 0;
            }

            switch (wparam) {
                case WMSZ_LEFT:
                    CGxDevice::ClampRectLeft(rect);
                    CGxDevice::ClampRectTopByAspect(rect);
                    break;

                case WMSZ_RIGHT:
                    CGxDevice::ClampRectRight(rect);
                    CGxDevice::ClampRectBottomByAspect(rect);
                    break;

                case WMSZ_TOP:
                    CGxDevice::ClampRectTop(rect);
                    CGxDevice::ClampRectLeftByAspect(rect);
                    break;

                case WMSZ_TOPLEFT:
                    CGxDevice::ClampRectTop(rect);
                    CGxDevice::ClampRectLeft(rect);
                    CGxDevice::ClampRectTopByAspect(rect);
                    CGxDevice::ClampRectLeftByAspect(rect);
                    break;

                case WMSZ_TOPRIGHT:
                    CGxDevice::ClampRectTop(rect);
                    CGxDevice::ClampRectRight(rect);
                    CGxDevice::ClampRectTopByAspect(rect);
                    CGxDevice::ClampRectRightByAspect(rect);
                    break;

                case WMSZ_BOTTOM:
                    CGxDevice::ClampRectBottom(rect);
                    CGxDevice::ClampRectRightByAspect(rect);
                    break;

                case WMSZ_BOTTOMLEFT:
                    CGxDevice::ClampRectBottom(rect);
                    CGxDevice::ClampRectLeft(rect);
                    CGxDevice::ClampRectLeftByAspect(rect);
                    CGxDevice::ClampRectBottomByAspect(rect);
                    break;

                case WMSZ_BOTTOMRIGHT:
                    CGxDevice::ClampRectBottom(rect);
                    CGxDevice::ClampRectRight(rect);
                    CGxDevice::ClampRectBottomByAspect(rect);
                    CGxDevice::ClampRectRightByAspect(rect);
                    break;

                default:
                    break;
            }

            sizingRect->left = rect.minX;
            sizingRect->bottom = rect.maxY;
            sizingRect->top = rect.minY;
            sizingRect->right = rect.maxX;

            return 1;
        }

        default:
            break;
    }

    if (device && device->m_windowProc) {
        return device->m_windowProc(hwnd, message, wparam, lparam);
    }

    return DefWindowProcA(hwnd, message, wparam, lparam);
}

// VERIFY: d8554d60 auto
// OFFSET: 0x0069FEE0
void CGxDeviceD3d9Ex::DeviceSaveDepthSurface() {
    if (!this->m_context) {
        return;
    }

    this->m_d3dDevice->GetDepthStencilSurface(&s_savedDepthSurface);
    s_savedDepthSurface->Release();
}

// VERIFY: 130ab589 auto
// OFFSET: 0x0069FF10
void CGxDeviceD3d9Ex::DeviceRestoreDepthSurface() {
    if (!this->m_context) {
        return;
    }

    this->m_d3dDevice->SetDepthStencilSurface(s_savedDepthSurface);
}

// VERIFY: 84dfbd5f manual
// OFFSET: 0x0068E570
void CGxDeviceD3d9Ex::LogCrashInfo(char* buffer, uint32_t size) {
    D3DDEVICE_CREATION_PARAMETERS parameters;
    this->m_d3dDevice->GetCreationParameters(&parameters);

    uint32_t adapterCount = this->m_d3d->GetAdapterCount();

    char line[260];
    SStrPrintf(line, sizeof(line), "Adapter Count: %d\r\n", adapterCount);
    SStrPack(buffer, line, size);

    for (uint32_t i = 0; i < adapterCount; i++) {
        SStrPrintf(line, sizeof(line), "\r\nAdapter %d%s:\r\n", i, parameters.AdapterOrdinal == i ? " (primary)" : "");
        SStrPack(buffer, line, size);

        D3DADAPTER_IDENTIFIER9 identifier;
        this->m_d3d->GetAdapterIdentifier(i, 0, &identifier);

        SStrPrintf(line, sizeof(line), "  Driver: %s\r\n", identifier.Driver);
        SStrPack(buffer, line, size);
        SStrPrintf(line, sizeof(line), "  Version: %d.%d.%04d.%04d\r\n", HIWORD(identifier.DriverVersion.HighPart), LOWORD(identifier.DriverVersion.HighPart), HIWORD(identifier.DriverVersion.LowPart), LOWORD(identifier.DriverVersion.LowPart));
        SStrPack(buffer, line, size);
        SStrPrintf(line, sizeof(line), "  Description: %s\r\n", identifier.Description);
        SStrPack(buffer, line, size);
        SStrPrintf(line, sizeof(line), "  DeviceName: %s\r\n", identifier.DeviceName);
        SStrPack(buffer, line, size);
    }
}

// VERIFY: 43218ef5 manual
// OFFSET: 0x006A12D0
void CGxDeviceD3d9Ex::ICreateReadbackSurface() {
    if (this->m_surface3B44) {
        return;
    }

    const CRect& window = this->DeviceDefWindow();
    D3DFORMAT format;

    if (this->m_format.m_window) {
        D3DDISPLAYMODE displayMode;

        if (SUCCEEDED(this->m_d3d->GetAdapterDisplayMode(0, &displayMode))) {
            format = displayMode.Format;
        } else {
            format = this->m_desktopDisplayMode.Format;
        }
    } else {
        format = s_GxFormatToD3dFormat[this->m_format.m_colorFormat];
    }

    this->m_d3dDevice->CreateRenderTarget(static_cast<UINT>(window.maxX - window.minX), static_cast<UINT>(window.maxY - window.minY), format, D3DMULTISAMPLE_NONE, 0, TRUE, &this->m_surface3B44, nullptr);
}

// VERIFY: fe072290 manual
// OFFSET: 0x006A13A0
void CGxDeviceD3d9Ex::DeviceSetRenderTarget(EGxBuffer buffer, CGxTex* texture, uint32_t plane) {
    if (!this->m_context) {
        return;
    }

    CGxDevice::TextureTarget& target = this->m_textureTarget[buffer];

    if (target.m_texture == texture && target.m_plane == plane) {
        return;
    }

    HoT::Profiler::Count(HoT::Profiler::Counter::RenderTargets);
    CGxDevice::DeviceSetRenderTarget(buffer, texture, plane);

    if (target.m_apiSpecific) {
        static_cast<LPDIRECT3DSURFACE9>(target.m_apiSpecific)->Release();
        target.m_apiSpecific = nullptr;
    }

    if (texture) {
        if (texture->m_needsCreation || (!texture->m_apiSpecificData && !texture->m_apiSpecificData2)) {
            this->ITexCreate(texture);
        }

        if (!texture->m_needsCreation && (texture->m_apiSpecificData || texture->m_apiSpecificData2)) {
            if (texture->m_target == GxTex_CubeMap) {
                static_cast<IDirect3DCubeTexture9*>(texture->m_apiSpecificData)->GetCubeMapSurface(s_faceTypes[plane], 0, reinterpret_cast<LPDIRECT3DSURFACE9*>(&target.m_apiSpecific));
            } else {
                static_cast<IDirect3DTexture9*>(texture->m_apiSpecificData)->GetSurfaceLevel(0, reinterpret_cast<LPDIRECT3DSURFACE9*>(&target.m_apiSpecific));
            }
        }
    }

    LPDIRECT3DSURFACE9 depthSurface = this->m_defDepthSurface;
    LPDIRECT3DSURFACE9 colorSurface = this->m_defColorSurface;

    if (this->m_textureTarget[GxBuffers_Color].m_apiSpecific) {
        colorSurface = static_cast<LPDIRECT3DSURFACE9>(this->m_textureTarget[GxBuffers_Color].m_apiSpecific);

        if (!this->m_textureTarget[GxBuffers_Depth].m_apiSpecific) {
            this->ICreateDepthStencilSurface(texture->m_width, texture->m_height);

            if (this->m_defDepthStencilSurface) {
                depthSurface = this->m_defDepthStencilSurface;
            }
        }
    }

    if (this->m_textureTarget[GxBuffers_Depth].m_apiSpecific) {
        depthSurface = static_cast<LPDIRECT3DSURFACE9>(this->m_textureTarget[GxBuffers_Depth].m_apiSpecific);
    }

    this->m_d3dDevice->SetRenderTarget(0, colorSurface);
    this->m_d3dDevice->SetDepthStencilSurface(depthSurface);

    GxXformSetViewport(this->m_viewport.m_x.m_l, this->m_viewport.m_x.m_h, this->m_viewport.m_y.m_l, this->m_viewport.m_y.m_h, this->m_viewport.m_z.m_l, this->m_viewport.m_z.m_h);

    this->m_viewportDirty = 1;
    this->m_scissorRectDirty = 1;
}

// VERIFY: b2b2eee4 auto
// OFFSET: 0x006A1530
void CGxDeviceD3d9Ex::DeviceResolveDepthBuffer(CGxTex* texture) {
    if (!this->m_context) {
        return;
    }

    if (texture && (texture->m_needsCreation || (!texture->m_apiSpecificData && !texture->m_apiSpecificData2))) {
        this->ITexCreate(texture);
    }

    this->m_d3dDevice->SetDepthStencilSurface(static_cast<LPDIRECT3DSURFACE9>(texture->m_apiSpecificData));
}

int32_t CGxDeviceD3d9Ex::DeviceCopySceneDepth(CGxTex* target) {
    if (!this->m_context || !target || this->m_textureTarget[GxBuffers_Color].m_apiSpecific || this->m_textureTarget[GxBuffers_Depth].m_apiSpecific) {
        return 0;
    }

    if (target->m_needsCreation || !target->m_apiSpecificData) {
        this->ITexCreate(target);
    }

    if (target->m_needsCreation || !target->m_apiSpecificData || !GxD3dSceneDepth::Copy(this->m_sceneDepth, this->m_d3dDevice, static_cast<IDirect3DTexture9*>(target->m_apiSpecificData))) {
        return 0;
    }

    // HoT: the copy drew outside the state cache, the restored streams and declaration are bound again on the next draw.
    this->m_d3dCurrentVertexDecl = nullptr;
    this->m_d3dCurrentIndexBuf = nullptr;

    for (uint32_t i = 0; i < 8; i++) {
        this->m_d3dVertexStreamBuf[i] = nullptr;
        this->m_d3dVertexStreamOfs[i] = 0xFFFFFFFF;
        this->m_d3dVertexStreamStride[i] = 0xFFFFFFFF;
    }

    this->m_primVertexDirty = 0xFFFFFFFF;
    return 1;
}

// VERIFY: f0575c02 manual
// OFFSET: 0x006A1580
void CGxDeviceD3d9Ex::DeviceCopyTex(CGxTex* source, uint32_t sourcePlane, CGxTex* dest, uint32_t destPlane) {
    LPDIRECT3DSURFACE9 sourceSurface = nullptr;
    LPDIRECT3DSURFACE9 destSurface = nullptr;

    if (source) {
        if (source->m_needsCreation || (!source->m_apiSpecificData && !source->m_apiSpecificData2)) {
            this->ITexCreate(source);
        }

        if (!source->m_needsCreation && (source->m_apiSpecificData || source->m_apiSpecificData2)) {
            if (source->m_target == GxTex_CubeMap) {
                static_cast<IDirect3DCubeTexture9*>(source->m_apiSpecificData)->GetCubeMapSurface(s_faceTypes[sourcePlane], 0, &sourceSurface);
            } else {
                static_cast<IDirect3DTexture9*>(source->m_apiSpecificData)->GetSurfaceLevel(0, &sourceSurface);
            }
        }
    }

    if (dest) {
        if (dest->m_needsCreation || (!dest->m_apiSpecificData && !dest->m_apiSpecificData2)) {
            this->ITexCreate(dest);
        }

        if (!dest->m_needsCreation && (dest->m_apiSpecificData || dest->m_apiSpecificData2)) {
            if (dest->m_target == GxTex_CubeMap) {
                static_cast<IDirect3DCubeTexture9*>(dest->m_apiSpecificData)->GetCubeMapSurface(s_faceTypes[destPlane], 0, &destSurface);
            } else {
                static_cast<IDirect3DTexture9*>(dest->m_apiSpecificData)->GetSurfaceLevel(0, &destSurface);
            }
        }
    }

    if (sourceSurface) {
        if (destSurface) {
            this->m_d3dDevice->StretchRect(sourceSurface, nullptr, destSurface, nullptr, D3DTEXF_NONE);
        }

        if (sourceSurface) {
            sourceSurface->Release();
        }
    }

    if (destSurface) {
        destSurface->Release();
    }
}

// VERIFY: 51491bd8 manual
// OFFSET: [0x006A19D0, 0x006A1C30]
CGxDeviceD3d9Ex::~CGxDeviceD3d9Ex() {
}

// VERIFY: bb060d44 manual
// OFFSET: 0x006A16D0
void CGxDeviceD3d9Ex::DeviceReadPixels(CiRect& rect, TSGrowableArray<CImVector>& pixels) {
    if (!this->m_context) {
        pixels.SetCount(0);
        return;
    }

    this->ClampRectToWindow(rect);

    uint32_t height = rect.maxY - rect.minY;
    uint32_t width = rect.maxX - rect.minX;
    uint32_t count = width * height;
    pixels.SetCount(count);

    LPDIRECT3DSURFACE9 surface = nullptr;
    HRESULT result;

    if (this->m_format.m_multisampleCount < 2) {
        result = this->m_d3dDevice->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &surface);
    } else {
        RECT sourceRect = { rect.minX, rect.minY, static_cast<LONG>(width), static_cast<LONG>(height) };

        this->ICreateReadbackSurface();

        if (!this->m_surface3B44) {
            return;
        }

        result = this->m_d3dDevice->StretchRect(this->m_defColorSurface, &sourceRect, this->m_surface3B44, &sourceRect, D3DTEXF_NONE);
        surface = this->m_surface3B44;
        surface->AddRef();
    }

    if (FAILED(result)) {
        return;
    }

    D3DLOCKED_RECT lockedRect;

    if (SUCCEEDED(surface->LockRect(&lockedRect, nullptr, D3DLOCK_READONLY))) {
        D3DSURFACE_DESC desc;
        surface->GetDesc(&desc);

        if (width <= desc.Width && height <= desc.Height) {
            const uint8_t* source = static_cast<const uint8_t*>(lockedRect.pBits);

            switch (desc.Format) {
                case D3DFMT_A8R8G8B8:
                case D3DFMT_X8R8G8B8: {
                    CImVector* dest = pixels.Ptr();

                    for (uint32_t y = height; y; y--) {
                        memcpy(dest, source, sizeof(CImVector) * width);
                        source += lockedRect.Pitch;
                        dest += width;
                    }

                    break;
                }

                case D3DFMT_R5G6B5: {
                    uint8_t* dest = reinterpret_cast<uint8_t*>(pixels.Ptr());

                    for (uint32_t y = height; y; y--) {
                        const uint8_t* row = source;

                        for (uint32_t x = width; x; x--) {
                            dest[3] = 0xFF;
                            dest[2] = row[1] & 0xF8;
                            dest[1] = (*reinterpret_cast<const uint16_t*>(row) >> 3) & 0xFC;
                            dest[0] = row[0] << 3;
                            dest += 4;
                            row += 2;
                        }

                        source += lockedRect.Pitch;
                    }

                    break;
                }

                case D3DFMT_X1R5G5B5:
                case D3DFMT_A1R5G5B5: {
                    uint8_t* dest = reinterpret_cast<uint8_t*>(pixels.Ptr());

                    for (uint32_t y = height; y; y--) {
                        const uint8_t* row = source;

                        for (uint32_t x = width; x; x--) {
                            dest[3] = 0xFF;
                            dest[2] = (*reinterpret_cast<const uint16_t*>(row) >> 7) & 0xF8;
                            dest[1] = (*reinterpret_cast<const uint16_t*>(row) >> 2) & 0xF8;
                            dest[0] = row[0] << 3;
                            dest += 4;
                            row += 2;
                        }

                        source += lockedRect.Pitch;
                    }

                    break;
                }

                default:
                    memset(pixels.Ptr(), 0xFF, sizeof(CImVector) * count);
                    break;
            }
        }

        surface->UnlockRect();
    }

    surface->Release();
}

// VERIFY: cbae93d5 manual
// OFFSET: 0x0069FAA0
int32_t CGxDeviceD3d9Ex::ICheckDepthStencilFormat(D3DFORMAT format) {
    return SUCCEEDED(this->m_d3d->CheckDeviceFormat(0, D3DDEVTYPE_HAL, this->m_devAdapterFormat, D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_SURFACE, format)) && SUCCEEDED(this->m_d3d->CheckDepthStencilMatch(0, D3DDEVTYPE_HAL, this->m_devAdapterFormat, this->m_devAdapterFormat, format));
}

// VERIFY: ab619505 manual
// OFFSET: 0x006A1950
void CGxDeviceD3d9Ex::DeviceReadDepths(CiRect& rect, TSGrowableArray<float>& depths) {
    this->ClampRectToWindow(rect);

    uint32_t count = (rect.maxY - rect.minY) * (rect.maxX - rect.minX);
    depths.SetCount(count);
    memset(depths.Ptr(), 0, sizeof(float) * count);
}

// VERIFY: b10bb861 manual
// OFFSET: 0x006A7160
int32_t CGxDeviceD3d9Ex::TexCopy(CGxTex* dest, const C2iVector& destPos, const C2iVector& sourcePos, const C2iVector& size, uint32_t level, uint32_t plane) {
    if (!this->m_context) {
        return 0;
    }

    if (dest->m_needsCreation || (!dest->m_apiSpecificData && !dest->m_apiSpecificData2)) {
        this->ITexCreate(dest);
    }

    if (dest->m_needsCreation || (!dest->m_apiSpecificData && !dest->m_apiSpecificData2)) {
        return 0;
    }

    RECT sourceRect = { sourcePos.x, sourcePos.y, sourcePos.x + size.x, sourcePos.y + size.y };
    RECT destRect = { destPos.x, destPos.y, destPos.x + size.x, destPos.y + size.y };

    LPDIRECT3DSURFACE9 surface;
    HRESULT result;

    if (dest->m_target == GxTex_CubeMap) {
        result = static_cast<IDirect3DCubeTexture9*>(dest->m_apiSpecificData)->GetCubeMapSurface(s_faceTypes[plane], level, &surface);
    } else {
        result = static_cast<IDirect3DTexture9*>(dest->m_apiSpecificData)->GetSurfaceLevel(level, &surface);
    }

    if (SUCCEEDED(result)) {
        result = this->m_d3dDevice->StretchRect(this->m_defColorSurface, &sourceRect, surface, &destRect, D3DTEXF_NONE);
        surface->Release();
    }

    return SUCCEEDED(result);
}

// VERIFY: 62e8a846 manual
// OFFSET: 0x006A7270
int32_t CGxDeviceD3d9Ex::TexStretch(CGxTex* dest, const CiRect* destRect, const CiRect* sourceRect, uint32_t level, uint32_t face) {
    if (!this->m_context) {
        return 0;
    }

    if (dest->m_needsCreation || (!dest->m_apiSpecificData && !dest->m_apiSpecificData2)) {
        this->ITexCreate(dest);
    }

    if (dest->m_needsCreation || (!dest->m_apiSpecificData && !dest->m_apiSpecificData2)) {
        return 0;
    }

    LPDIRECT3DSURFACE9 surface;
    HRESULT result;

    if (dest->m_target == GxTex_CubeMap) {
        result = static_cast<IDirect3DCubeTexture9*>(dest->m_apiSpecificData)->GetCubeMapSurface(s_faceTypes[face], level, &surface);
    } else {
        result = static_cast<IDirect3DTexture9*>(dest->m_apiSpecificData)->GetSurfaceLevel(level, &surface);
    }

    if (SUCCEEDED(result)) {
        RECT d3dDestRect = { 0, 0, 0, 0 };

        if (destRect) {
            d3dDestRect.left = destRect->minX;
            d3dDestRect.top = destRect->minY;
            d3dDestRect.right = destRect->maxX;
            d3dDestRect.bottom = destRect->maxY;
        }

        RECT d3dSourceRect = { 0, 0, 0, 0 };

        if (sourceRect) {
            d3dSourceRect.left = sourceRect->minX;
            d3dSourceRect.top = sourceRect->minY;
            d3dSourceRect.right = sourceRect->maxX;
            d3dSourceRect.bottom = sourceRect->maxY;
        }

        D3DTEXTUREFILTERTYPE filter;

        if (destRect && sourceRect && d3dDestRect.right - d3dDestRect.left == d3dSourceRect.right - d3dSourceRect.left && d3dDestRect.bottom - d3dDestRect.top == d3dSourceRect.bottom - d3dSourceRect.top) {
            filter = D3DTEXF_NONE;
        } else {
            filter = D3DTEXF_LINEAR;
        }

        result = this->m_d3dDevice->StretchRect(this->m_defColorSurface, sourceRect ? &d3dSourceRect : nullptr, surface, destRect ? &d3dDestRect : nullptr, filter);
        surface->Release();
    }

    return SUCCEEDED(result);
}

// VERIFY: fcffbd1c auto
// OFFSET: 0x006A5D50
void CGxDeviceD3d9Ex::IShaderReload(CGxShader* shader, const char* path, const char* name) {
    switch (shader->m_target) {
        case GxSh_Vertex:
            if (shader->m_refCount == 1) {
                if (shader->m_apiSpecific) {
                    static_cast<LPDIRECT3DVERTEXSHADER9>(shader->m_apiSpecific)->Release();
                    shader->m_apiSpecific = nullptr;
                }

                shader->m_loaded = 0;
            }

            this->IShaderLoad(&shader, GxSh_Vertex, path, name, 1);
            this->IShaderCreateVertex(shader);
            break;

        case GxSh_Pixel:
            if (shader->m_refCount == 1) {
                if (shader->m_apiSpecific) {
                    static_cast<LPDIRECT3DPIXELSHADER9>(shader->m_apiSpecific)->Release();
                    shader->m_apiSpecific = nullptr;
                }

                shader->m_loaded = 0;
            }

            this->IShaderLoad(&shader, GxSh_Pixel, path, name, 1);
            this->IShaderCreatePixel(shader);
            break;

        default:
            break;
    }
}

// VERIFY: 7f0fd994 auto
// OFFSET: 0x006A7940
void CGxDeviceD3d9Ex::ICreateDepthStencilSurface(uint32_t width, uint32_t height) {
    if (this->m_defDepthStencilSurface) {
        D3DSURFACE_DESC desc;

        if (SUCCEEDED(this->m_defDepthStencilSurface->GetDesc(&desc)) && desc.Width >= width && desc.Height >= height) {
            return;
        }

        this->m_defDepthStencilSurface->Release();
        this->m_defDepthStencilSurface = nullptr;
    }

    D3DFORMAT formats[3] = { D3DFMT_D24S8, D3DFMT_D24X8, D3DFMT_D32 };

    for (uint32_t i = 0; i < 3; i++) {
        D3DFORMAT format = formats[i];

        if (this->ICheckDepthStencilFormat(format)) {
            this->m_d3dDevice->CreateDepthStencilSurface(width, height, format, D3DMULTISAMPLE_NONE, 0, FALSE, &this->m_defDepthStencilSurface, nullptr);
        }

        if (this->m_defDepthStencilSurface) {
            break;
        }
    }
}

// VERIFY: ca604f71 manual
// OFFSET: 0x0068C220
CGxDevice* CreateCGxDeviceD3d9Ex() {
    void* mem = SMemAlloc(sizeof(CGxDeviceD3d9Ex), __FILE__, __LINE__, 0);

    if (!mem) {
        return nullptr;
    }

    return new (mem) CGxDeviceD3d9Ex();
}

// VERIFY: cec88572 manual
// OFFSET: 0x006A1A90
CGxDeviceD3d9Ex::CGxDeviceD3d9Ex() : m_desktopDisplayMode() {
    this->m_d3dStereoConvergence = 1.0f;
    this->m_d3dStereoSeparation = 25.0f;
    this->m_api = GxApi_D3d9Ex;
    this->m_hwnd = nullptr;
    this->m_d3dLib = nullptr;
    this->m_d3d = nullptr;
    this->m_d3dDevice = nullptr;
    this->m_d3dIsHwDevice = 0;
    this->m_d3dNVAPI = 0;
    this->m_d3dStereoEnabled = 0;
    this->m_d3dStereoRestore = 0;
    this->m_d3dStereoHandle = 0;
    this->m_d3dStereoDirty = 0;
    this->m_caps.m_colorFormat = GxCF_argb;
    this->m_caps.unk_0018 = 1;
    memset(this->m_deviceStates, 0xFF, sizeof(this->m_deviceStates));
    memset(this->m_texEnabled, 0, sizeof(this->m_texEnabled));
    memset(this->m_d3dVertexDecl, 0, sizeof(this->m_d3dVertexDecl));
    this->m_defDepthStencilSurface = nullptr;
    this->m_defColorSurface = nullptr;
    this->m_defDepthSurface = nullptr;
    this->m_surface3B44 = nullptr;
    this->m_eventQuery = nullptr;
    this->m_hwCursorDirty = 1;
    this->m_hwCursorTexture = nullptr;
    this->m_hwCursorBitmap = nullptr;

    memset(this->m_scratchTextures, 0, sizeof(this->m_scratchTextures));

    this->m_texCacheUsed = 0;
    this->m_texCacheSize = 0x1000000;
    this->DeviceCreatePools();
    this->DeviceCreateStreamBufs();
}

// VERIFY: 8b424fae manual
// OFFSET: 0x006A5FE0
int32_t CGxDeviceD3d9Ex::ITexAllocD3dTexture(CGxTex* texId) {
    HoT::Profiler::Scope profilerScope(HoT::Profiler::Zone::TexCreate);
    HoT::Profiler::Count(HoT::Profiler::Counter::TexCreates);
    uint32_t width;
    uint32_t height;
    uint32_t baseMip;
    uint32_t mipCount;
    this->ITexWHDStartEnd(texId, width, height, baseMip, mipCount);

    DWORD usage = 0;

    if (texId->m_flags.m_renderTarget) {
        usage = D3DUSAGE_RENDERTARGET;

        if (texId->m_flags.m_generateMipMaps) {
            usage = D3DUSAGE_RENDERTARGET | D3DUSAGE_AUTOGENMIPMAP;
        }

        if (texId->m_format == GxTex_D24X8) {
            usage = D3DUSAGE_DEPTHSTENCIL;
        }
    }

    D3DFORMAT format = s_GxTexFmtToD3dFmt[texId->m_format];
    uint32_t levels = mipCount - baseMip;
    void* texture;
    HRESULT result;

    if (texId->m_target == GxTex_CubeMap) {
        result = this->m_d3dDevice->CreateCubeTexture(width, levels, usage, format, D3DPOOL_DEFAULT, reinterpret_cast<LPDIRECT3DCUBETEXTURE9*>(&texture), nullptr);
    } else {
        result = this->m_d3dDevice->CreateTexture(width, height, levels, usage, format, D3DPOOL_DEFAULT, reinterpret_cast<LPDIRECT3DTEXTURE9*>(&texture), nullptr);
    }

    if (FAILED(result)) {
        return 0;
    }

    texId->m_apiSpecificData = texture;

    if (!texId->m_flags.m_renderTarget) {
        this->m_texCacheUsed += this->ITexBitsSize(texId, 0xFFFFFFFF, 0xFFFFFFFF);
    }

    return 1;
}

// VERIFY: 7c75275f auto
// OFFSET: 0x006A60B0
void CGxDeviceD3d9Ex::TexSetCacheSize(uint32_t size) {
    this->m_texCacheSize = size > this->m_texMemBudget ? size : this->m_texMemBudget;
}

// VERIFY: 28216b7e manual
// OFFSET: 0x006A60C0
LPDIRECT3DSURFACE9 CGxDeviceD3d9Ex::ITexLockScratch(EGxTexFormat format, uint32_t width, uint32_t height, D3DLOCKED_RECT& lockedRect) {
    CGxDeviceD3d9Ex::ScratchTexture& scratch = this->m_scratchTextures[format];
    RECT rect = { 0, 0, static_cast<LONG>(width), static_cast<LONG>(height) };

    for (uint32_t attempt = 0; attempt <= ScratchTexture::SLOTS; attempt++) {
        uint32_t slot = (scratch.m_index + attempt) % ScratchTexture::SLOTS;
        LPDIRECT3DTEXTURE9& texture = scratch.m_textures[slot];

        if (texture && (scratch.m_width[slot] < width || scratch.m_height[slot] < height)) {
            texture->Release();
            texture = nullptr;
        }

        if (!texture) {
            uint32_t scratchWidth = width > 2048 ? width : 2048;
            uint32_t scratchHeight = height > 2048 ? height : 2048;

            if (FAILED(this->m_d3dDevice->CreateTexture(scratchWidth, scratchHeight, 1, 0, s_GxTexFmtToD3dFmt[format], D3DPOOL_SYSTEMMEM, &texture, nullptr))) {
                texture = nullptr;
                return nullptr;
            }

            scratch.m_width[slot] = scratchWidth;
            scratch.m_height[slot] = scratchHeight;
        }

        LPDIRECT3DSURFACE9 surface = nullptr;

        if (FAILED(texture->GetSurfaceLevel(0, &surface))) {
            return nullptr;
        }

        HRESULT result = surface->LockRect(&lockedRect, &rect, attempt < ScratchTexture::SLOTS ? D3DLOCK_DONOTWAIT : 0);

        if (SUCCEEDED(result)) {
            scratch.m_index = (slot + 1) % ScratchTexture::SLOTS;
            return surface;
        }

        surface->Release();
    }

    return nullptr;
}

LPDIRECT3DTEXTURE9 CGxDeviceD3d9Ex::ITexAcquireStaging(EGxTexFormat format, uint32_t width, uint32_t height, uint32_t levels) {
    for (StagingTexture& staging : this->m_staging) {
        if (staging.m_format != format || staging.m_width != width || staging.m_height != height || staging.m_levels != levels) {
            continue;
        }

        if (this->m_stagingFrame - staging.m_frame < STAGING_FRAMES_IN_FLIGHT) {
            continue;
        }

        D3DLOCKED_RECT lockedRect;

        if (FAILED(staging.m_texture->LockRect(0, &lockedRect, nullptr, D3DLOCK_DONOTWAIT))) {
            HoT::Profiler::Count(HoT::Profiler::Counter::TexStagingBusy);
            continue;
        }

        staging.m_texture->UnlockRect(0);
        staging.m_frame = this->m_stagingFrame;
        return staging.m_texture;
    }

    size_t bytes = (static_cast<size_t>(width) * height * CGxDevice::s_texFormatBitDepth[format] / 8) * 4 / 3;

    if (this->m_stagingBytes + bytes > STAGING_POOL_BYTES) {
        return nullptr;
    }

    HoT::Profiler::Scope profilerScope(HoT::Profiler::Zone::TexStagingCreate);
    LPDIRECT3DTEXTURE9 texture = nullptr;

    if (FAILED(this->m_d3dDevice->CreateTexture(width, height, levels, 0, s_GxTexFmtToD3dFmt[format], D3DPOOL_SYSTEMMEM, &texture, nullptr))) {
        return nullptr;
    }

    this->m_staging.push_back({ texture, format, width, height, levels, bytes, this->m_stagingFrame });
    this->m_stagingBytes += bytes;
    return texture;
}

void CGxDeviceD3d9Ex::ITexTrimStaging(int32_t all) {
    for (size_t i = 0; i < this->m_staging.size();) {
        StagingTexture& staging = this->m_staging[i];

        if (!all && this->m_stagingFrame - staging.m_frame < STAGING_IDLE_FRAMES) {
            i++;
            continue;
        }

        staging.m_texture->Release();
        this->m_stagingBytes -= staging.m_bytes;
        staging = this->m_staging.back();
        this->m_staging.pop_back();
    }
}

// VERIFY: 9294c6f5 auto
// OFFSET: 0x006A6130
void CGxDeviceD3d9Ex::ITexUploadRect(CGxTex* texId, uint32_t face, uint32_t level, const RECT& rect, const void* bits, uint32_t pitch, EGxTexFormat bitsFormat) {
    LPDIRECT3DSURFACE9 surface = nullptr;
    HRESULT result;

    if (texId->m_target == GxTex_CubeMap) {
        result = static_cast<IDirect3DCubeTexture9*>(texId->m_apiSpecificData)->GetCubeMapSurface(s_faceTypes[face], level, &surface);
    } else {
        result = static_cast<IDirect3DTexture9*>(texId->m_apiSpecificData)->GetSurfaceLevel(level, &surface);
    }

    if (FAILED(result) || !surface) {
        return;
    }

    C2iVector size;
    size.x = rect.right - rect.left;
    size.y = rect.bottom - rect.top;

    D3DLOCKED_RECT lockedRect;
    LPDIRECT3DSURFACE9 scratchSurface = this->ITexLockScratch(texId->m_format, size.x, size.y, lockedRect);

    if (scratchSurface) {
        Blit(size, BlitAlpha_0, bits, pitch, GxGetBlitFormat(bitsFormat), lockedRect.pBits, lockedRect.Pitch, GxGetBlitFormat(texId->m_format));
        scratchSurface->UnlockRect();

        RECT sourceRect = { 0, 0, size.x, size.y };
        POINT point = { rect.left, rect.top };
        this->m_d3dDevice->UpdateSurface(scratchSurface, &sourceRect, surface, &point);
        scratchSurface->Release();
    }

    surface->Release();
}

// VERIFY: 87b48313 manual
// OFFSET: 0x006A63E0
void CGxDeviceD3d9Ex::ITexUpload(CGxTex* texId) {
    HoT::LuaRuntime::Timer timer(HoT::LuaRuntime::Phase::TexUpload);
    HoT::Profiler::Scope profilerScope(HoT::Profiler::Zone::TexUpload);
    HoT::Profiler::Count(HoT::Profiler::Counter::TexUploads);

    if (HoT::Profiler::g_enabled) {
        HoT::Profiler::Count(HoT::Profiler::Counter::TexUploadBytes, this->ITexBitsSize(texId, 0xFFFFFFFF, 0xFFFFFFFF));
    }

    uint32_t texelStrideInBytes;
    const void* texels = nullptr;

    {
        HoT::Profiler::Scope callbackScope(HoT::Profiler::Zone::TexCallbacks);
        texId->m_userFunc(GxTex_Lock, texId->m_width, texId->m_height, 0, 0, texId->m_userArg, texelStrideInBytes, texels);
    }

    uint32_t width;
    uint32_t height;
    uint32_t baseMip;
    uint32_t mipCount;
    this->ITexWHDStartEnd(texId, width, height, baseMip, mipCount);

    int32_t compressed = texId->m_dataFormat >= GxTex_Dxt1 && texId->m_dataFormat <= GxTex_Dxt5;
    uint32_t faceCount = texId->m_target == GxTex_CubeMap ? GxTexCubeFaces_Last : 1;
    LPDIRECT3DTEXTURE9 staging = nullptr;

    if (texId->m_target != GxTex_CubeMap && texId->m_apiSpecificData && !texId->m_flags.m_renderTarget && texId->m_updateRect.minX <= 0 && texId->m_updateRect.minY <= 0 && texId->m_updateRect.maxX >= static_cast<int32_t>(texId->m_width) && texId->m_updateRect.maxY >= static_cast<int32_t>(texId->m_height)) {
        HoT::Profiler::Scope acquireScope(HoT::Profiler::Zone::TexStagingAcquire);
        staging = this->ITexAcquireStaging(texId->m_format, width, height, mipCount - baseMip);

        if (!staging) {
            HoT::Profiler::Count(HoT::Profiler::Counter::TexStagingMisses);
        }
    }

    for (uint32_t face = 0; face < faceCount; face++) {
        uint32_t mipWidth = width;
        uint32_t mipHeight = height;
        uint32_t level = 0;

        for (uint32_t mip = baseMip; mip != mipCount; mip++, level++) {
            texels = nullptr;

            {
                HoT::Profiler::Scope callbackScope(HoT::Profiler::Zone::TexCallbacks);
                texId->m_userFunc(GxTex_Latch, mipWidth, mipHeight, face, mip, texId->m_userArg, texelStrideInBytes, texels);
            }

            if (staging && texels && texelStrideInBytes) {
                C2iVector size;
                size.x = compressed ? (mipWidth + 3) & ~3u : mipWidth;
                size.y = compressed ? (mipHeight + 3) & ~3u : mipHeight;
                D3DLOCKED_RECT lockedRect;
                HRESULT locked;

                {
                    HoT::Profiler::Scope blitScope(HoT::Profiler::Zone::TexStagingBlit);
                    locked = staging->LockRect(level, &lockedRect, nullptr, 0);

                    if (SUCCEEDED(locked)) {
                        Blit(size, BlitAlpha_0, texels, texelStrideInBytes, GxGetBlitFormat(texId->m_dataFormat), lockedRect.pBits, lockedRect.Pitch, GxGetBlitFormat(texId->m_format));
                        staging->UnlockRect(level);
                    }
                }

                if (SUCCEEDED(locked)) {
                    HoT::Profiler::Scope copyScope(HoT::Profiler::Zone::TexStagingCopy);

                    LPDIRECT3DSURFACE9 source = nullptr;
                    LPDIRECT3DSURFACE9 dest = nullptr;

                    if (SUCCEEDED(staging->GetSurfaceLevel(level, &source)) && SUCCEEDED(static_cast<IDirect3DTexture9*>(texId->m_apiSpecificData)->GetSurfaceLevel(level, &dest))) {
                        this->m_d3dDevice->UpdateSurface(source, nullptr, dest, nullptr);
                    }

                    if (source) {
                        source->Release();
                    }

                    if (dest) {
                        dest->Release();
                    }
                }
            } else if (texels && texelStrideInBytes && texId->m_apiSpecificData && !texId->m_flags.m_renderTarget) {
                RECT rect;
                rect.left = texId->m_updateRect.minX >> mip;
                rect.top = texId->m_updateRect.minY >> mip;
                rect.bottom = rect.top + 1 > texId->m_updateRect.maxY >> mip ? rect.top + 1 : texId->m_updateRect.maxY >> mip;
                rect.right = rect.left + 1 > texId->m_updateRect.maxX >> mip ? rect.left + 1 : texId->m_updateRect.maxX >> mip;

                if (compressed) {
                    rect.top &= ~3;
                    rect.left &= ~3;
                    rect.bottom = (rect.bottom + 3) & ~3;
                    rect.right = (rect.right + 3) & ~3;
                }

                const uint8_t* src = static_cast<const uint8_t*>(texels);

                if (!texId->m_flags.m_bit15) {
                    EGxTexFormat dataFormat = texId->m_dataFormat;

                    if (compressed) {
                        src += s_texFormatBytesPerBlock[dataFormat] * (rect.left >> 2) + texelStrideInBytes * (rect.top >> 2);
                    } else {
                        src += ((rect.left * s_texFormatBitDepth[dataFormat]) >> 3) + texelStrideInBytes * rect.top;
                    }
                }

                this->ITexUploadRect(texId, face, level, rect, src, texelStrideInBytes, texId->m_dataFormat);
            }

            mipHeight >>= 1;
            mipWidth >>= 1;

            if (!mipWidth) {
                mipWidth = 1;
            }

            if (!mipHeight) {
                mipHeight = 1;
            }
        }
    }

    texels = nullptr;
    HoT::Profiler::Scope callbackScope(HoT::Profiler::Zone::TexCallbacks);
    texId->m_userFunc(GxTex_Unlock, texId->m_width, texId->m_height, 0, 0, texId->m_userArg, texelStrideInBytes, texels);
}

// VERIFY: c7790afe manual
// OFFSET: 0x006A66C0
void CGxDeviceD3d9Ex::ITexTakeD3dTexture(CGxTex* dest, CGxTex* source, int32_t sourceDestroyed) {
    dest->m_apiSpecificData = source->m_apiSpecificData;
    source->m_apiSpecificData = nullptr;
    source->m_link2.Unlink();

    if (sourceDestroyed) {
        CGxDevice::TexDestroy(source);
    } else {
        this->ITexMarkLost(source);
    }
}

void CGxDeviceD3d9Ex::ITexMarkLost(CGxTex* texId) {
    if (texId->m_flags.m_renderTarget) {
        return;
    }

    texId->m_needsUpdate = 1;
    texId->m_updateRect.minY = 0;
    texId->m_updateRect.minX = 0;
    texId->m_updateRect.maxY = texId->m_height;
    texId->m_updateRect.maxX = texId->m_width;
}

// VERIFY: ae3317ab manual
// OFFSET: 0x006A6730
void CGxDeviceD3d9Ex::ITexUnlinkBound() {
    for (uint32_t i = GxRs_Texture0; i <= GxRs_Texture15; i++) {
        CGxTex* texId = static_cast<CGxTex*>(this->m_appRenderStates[i].m_value.m_data.p);

        if (texId && !texId->m_flags.m_renderTarget) {
            texId->m_link2.Unlink();
        }
    }
}

// VERIFY: edea0adf auto
// OFFSET: 0x006A6880
void CGxDeviceD3d9Ex::ITexReleaseD3dTexture(CGxTex* texId) {
    IDirect3DBaseTexture9* texture = static_cast<IDirect3DBaseTexture9*>(texId->m_apiSpecificData);

    if (!texture) {
        return;
    }

    if (!texId->m_flags.m_renderTarget) {
        this->m_texCacheUsed -= this->ITexBitsSize(texId, 0xFFFFFFFF, 0xFFFFFFFF);
    }

    texture->Release();
    texId->m_apiSpecificData = nullptr;
    texId->m_link2.Unlink();
    this->ITexMarkLost(texId);
}

// VERIFY: b9a5e5a7 manual
// OFFSET: 0x006A68F0
void CGxDeviceD3d9Ex::ITexForceRecreation(int32_t all) {
    for (uint32_t i = 0; i < GxTexFormats_Last; i++) {
        for (uint32_t slot = 0; slot < ScratchTexture::SLOTS; slot++) {
            if (this->m_scratchTextures[i].m_textures[slot]) {
                this->m_scratchTextures[i].m_textures[slot]->Release();
                this->m_scratchTextures[i].m_textures[slot] = nullptr;
            }
        }
    }

    this->ITexTrimStaging(1);

    CGxTex* next;

    for (CGxTex* texId = this->m_texDestroyList.Head(); !this->m_texDestroyList.IsEnd(texId); texId = next) {
        next = this->m_texDestroyList.RawNext(texId);
        this->ITexReleaseD3dTexture(texId);
        CGxDevice::TexDestroy(texId);
    }

    int32_t keepTextures = !all && this->m_d3dDeviceEx && !this->m_resetLosesResources;

    for (CGxTex* texId = this->m_textures.Head(); texId; texId = this->m_textures.Next(texId)) {
        if (keepTextures && !texId->m_flags.m_renderTarget) {
            continue;
        }

        this->ITexReleaseD3dTexture(texId);

        if (all || texId->m_flags.m_renderTarget) {
            if (texId->m_apiSpecificData2) {
                delete[] static_cast<uint8_t*>(texId->m_apiSpecificData2);
                texId->m_apiSpecificData2 = nullptr;
            }

            // STATIC: 0x00C60764
            static CiRect s_updateRect;

            texId->m_needsCreation = 1;
            this->TexMarkForUpdate(texId, s_updateRect, 0);

            uint32_t texelStrideInBytes;
            const void* texels;
            texId->m_userFunc(GxTex_Recreate, texId->m_width, texId->m_height, 0, 0, texId->m_userArg, texelStrideInBytes, texels);
        }
    }

    if (this->m_hwnd && this->m_d3dDevice) {
        this->NotifyOnTextureRecreation();
    }
}

// VERIFY: a4205c5c manual
// OFFSET: 0x006A6BC0
int32_t CGxDeviceD3d9Ex::ITexEvictFor(CGxTex* texId, uint32_t size) {
    for (CGxTex* cached = this->m_texCacheList.Tail(); cached && cached->m_lastUsedFrame == static_cast<uint32_t>(this->m_frameCount); cached = this->m_texCacheList.Prev(cached)) {
        if (texId->m_flags.m_filter == cached->m_flags.m_filter && texId->m_flags.m_renderTarget == cached->m_flags.m_renderTarget && texId->m_format == cached->m_format && texId->m_target == cached->m_target && texId->m_width == cached->m_width && texId->m_height == cached->m_height) {
            this->ITexTakeD3dTexture(texId, cached, 0);
            return 1;
        }
    }

    CGxTex* oldest;

    while ((oldest = this->m_texCacheList.Tail()) != nullptr) {
        this->ITexReleaseD3dTexture(oldest);

        if (size + this->m_texCacheUsed < this->m_texCacheSize && this->ITexAllocD3dTexture(texId)) {
            return 1;
        }
    }

    return 0;
}

// VERIFY: dd051bf3 manual
// OFFSET: 0x006A6D20
void CGxDeviceD3d9Ex::ITexLinkBound() {
    for (uint32_t i = GxRs_Texture0; i <= GxRs_Texture15; i++) {
        CGxTex* texId = static_cast<CGxTex*>(this->m_appRenderStates[i].m_value.m_data.p);

        if (texId && !texId->m_flags.m_renderTarget && texId->m_apiSpecificData) {
            texId->m_lastUsedFrame = this->m_frameCount;
            this->m_texCacheList.LinkToTail(texId);
        }
    }
}

// VERIFY: 893e539c manual
// OFFSET: 0x006A6D70
void CGxDeviceD3d9Ex::ITexAcquire(CGxTex* texId) {
    texId->m_lastUsedFrame = this->m_frameCount - 1;

    for (CGxTex* destroyed = this->m_texDestroyList.Head(); destroyed; destroyed = this->m_texDestroyList.Next(destroyed)) {
        if (texId->m_flags.m_filter == destroyed->m_flags.m_filter && texId->m_flags.m_renderTarget == destroyed->m_flags.m_renderTarget && texId->m_format == destroyed->m_format && texId->m_target == destroyed->m_target && texId->m_width == destroyed->m_width && texId->m_height == destroyed->m_height) {
            this->ITexTakeD3dTexture(texId, destroyed, 1);
            return;
        }
    }

    uint32_t size = this->ITexBitsSize(texId, 0xFFFFFFFF, 0xFFFFFFFF);

    if (size + this->m_texCacheUsed < this->m_texCacheSize && this->ITexAllocD3dTexture(texId)) {
        return;
    }

    for (CGxTex* cached = this->m_texCacheList.Head(); cached && cached->m_lastUsedFrame != static_cast<uint32_t>(this->m_frameCount); cached = this->m_texCacheList.Next(cached)) {
        if (texId->m_flags.m_filter == cached->m_flags.m_filter && texId->m_flags.m_renderTarget == cached->m_flags.m_renderTarget && texId->m_format == cached->m_format && texId->m_target == cached->m_target && texId->m_width == cached->m_width && texId->m_height == cached->m_height) {
            this->ITexTakeD3dTexture(texId, cached, 0);
            return;
        }
    }

    while (true) {
        CGxTex* oldest = this->m_texCacheList.Head();

        if (!oldest || oldest->m_lastUsedFrame == static_cast<uint32_t>(this->m_frameCount)) {
            this->ITexUnlinkBound();
            int32_t found = this->ITexEvictFor(texId, size);
            this->ITexLinkBound();

            if (!found) {
                this->ITexAllocD3dTexture(texId);
            }

            return;
        }

        this->ITexReleaseD3dTexture(oldest);

        if (size + this->m_texCacheUsed < this->m_texCacheSize && this->ITexAllocD3dTexture(texId)) {
            return;
        }
    }
}

// VERIFY: da1e5417 auto
// OFFSET: 0x006A7040
void CGxDeviceD3d9Ex::ITexTouch(CGxTex* texId) {
    if (!texId->m_flags.m_renderTarget && texId->m_apiSpecificData && texId->m_lastUsedFrame != static_cast<uint32_t>(this->m_frameCount)) {
        texId->m_lastUsedFrame = this->m_frameCount;
        this->m_texCacheList.LinkToTail(texId);
    }
}
