#ifndef WOW_SOURCE_LIQUIDSYSTEM_LIQUID_H
#define WOW_SOURCE_LIQUIDSYSTEM_LIQUID_H

#include <cstddef>
#include <cstdint>
#include "Engine/Source/Base/CDataAllocator.h"
#include "Engine/Source/Gx/Types.h"
#include "Engine/Source/Storm/H/stpl.h"
#include "Engine/Source/Tempest/C2Vector.h"
#include "Engine/Source/Tempest/C3Vector.h"
#include "Engine/Source/Tempest/C44Matrix.h"
#include "Engine/Source/Tempest/C4Vector.h"
#include "Engine/Source/Tempest/CAaSphere.h"
#include "Engine/Source/Tempest/CImVector.h"
#include "WoW/Source/LiquidSystem/Types.h"

template <class T>
class IDatabase;
class CGxShader;
class CGxTex;
class CM2Lighting;
class CTexture;
class LiquidMaterialRec;
class LiquidTypeRec;

namespace HoT::Liquid {
    struct ModernLiquidType;
}

enum PROC_TEXTURE : int32_t {
    PROC_TEXTURE_UNKNOWN_0 = 0,
    PROC_TEXTURE_WMO_WATER = 1,
    PROC_TEXTURE_RIVER_DEPTH = 2,
    PROC_TEXTURE_OCEAN_DEPTH = 3,
    NUM_PROC_TEXTURES = 4,
};

namespace Liquid {
    class CInstance;
    class CMaterialSettings;
    class IWaveManager;
    class IEnvironment;
    class IGeomFactory;

    struct VSLight {
        /* 0000 */ C4Vector m_position;
        /* 0010 */ C4Vector m_color;
        /* 0020 */ C4Vector m_attenuation;
    };

    struct VSConstants {
        /* 0000 */ C44Matrix m_projection;
        /* 0040 */ C4Vector m_fog;
        /* 0050 */ C44Matrix m_modelView;
        /* 0090 */ C44Matrix m_texTransforms[6];
        /* 0210 */ C4Vector m_sunDir;
        /* 0220 */ C4Vector m_sunAmbient;
        /* 0230 */ C4Vector m_sunDiffuse;
        /* 0240 */ C4Vector m_sunSpecular;
        /* 0250 */ VSLight m_lights[3];
    };

    struct VSWaveConstants {
        /* 0000 */ float m_directionalPhase[4];
        /* 0010 */ float m_circularPhase[4];
        /* 0020 */ C4Vector m_directionalWaves[3];
        /* 0050 */ float unk_0050[4];
        /* 0060 */ float unk_0060[4];
        /* 0070 */ C4Vector m_circularWaves[3];
        /* 00A0 */ float unk_00A0[4];
        /* 00B0 */ float unk_00B0[4];
    };

    struct PSConstants {
        /* 0000 */ C44Matrix m_modelViewProj;
        /* 0040 */ C4Vector m_fogColor;
        /* 0050 */ C4Vector m_cameraPos;
    };

    struct PSProcWaterConstants {
        /* 0000 */ C4Vector m_sunDir;
        /* 0010 */ C4Vector m_sunAmbient;
        /* 0020 */ C4Vector m_sunDiffuse;
        /* 0030 */ C4Vector m_sunSpecular;
        /* 0040 */ float m_params[8];
    };

    class IEnvironment {
        public:
        virtual ~IEnvironment();
        virtual void Release() = 0;
        virtual void SetInteriorFog(int32_t interiorFog) = 0;
        virtual void SelectLights(CM2Lighting* lighting) = 0;
        // HoT: true inside a WMO, where retail water takes its color from the WMO liquid material instead of the day/night bands.
        virtual bool IsInterior();
    };

    class IWaveManager {
        public:
        virtual ~IWaveManager();
        virtual void AddRef() = 0;
        virtual void Release() = 0;
        virtual void* GetData() = 0;
        virtual int32_t GetCount() = 0;
    };

    class IGeomFactory {
        public:
        virtual ~IGeomFactory();
        virtual void Release() = 0;
        virtual void GetBuffers(EGxVertexBufferFormat format, CGxBuf** vertexBuf, CGxBuf** indexBuf, CGxBatch* batch) = 0;
        virtual void Purge() = 0;
        virtual bool SetTransform(C44Matrix* transform) = 0;
        // HoT: true when texCoord1.y carries the surface height above the terrain, which retail reads from scene depth.
        virtual bool HasTerrainDepth();
    };

    class IMaterial {
        public:
        virtual ~IMaterial();
        virtual void Release() = 0;
        virtual void Render(IEnvironment* environment, IGeomFactory* geomFactory, IWaveManager* waveManager, const C3Vector& cameraPos, const C44Matrix* transform, const CAaSphere* bounds, CMaterialSettings* settings) = 0;
    };

    class CMaterialProcWater : public IMaterial {
        public:
        static int32_t s_refCount;
        static CGxShader* s_vertexShaders[4];
        static CGxShader* s_pixelShader;

        static CMaterialProcWater* Create();

        virtual ~CMaterialProcWater();
        virtual void Release();
        virtual void Render(IEnvironment* environment, IGeomFactory* geomFactory, IWaveManager* waveManager, const C3Vector& cameraPos, const C44Matrix* transform, const CAaSphere* bounds, CMaterialSettings* settings);

        CMaterialProcWater();
    };

    class CMaterialProcWaterFFP : public IMaterial {
        public:
        static CMaterialProcWaterFFP* Create();

        virtual void Release();
        virtual void Render(IEnvironment* environment, IGeomFactory* geomFactory, IWaveManager* waveManager, const C3Vector& cameraPos, const C44Matrix* transform, const CAaSphere* bounds, CMaterialSettings* settings);
    };

    class CMaterialWater : public IMaterial {
        public:
        static int32_t s_refCount;
        static CGxShader* s_vertexShaders[4];
        static CGxShader* s_pixelShader;

        static CMaterialWater* Create();

        virtual ~CMaterialWater();
        virtual void Release();
        virtual void Render(IEnvironment* environment, IGeomFactory* geomFactory, IWaveManager* waveManager, const C3Vector& cameraPos, const C44Matrix* transform, const CAaSphere* bounds, CMaterialSettings* settings);

        CMaterialWater();
    };

    class CMaterialWaterNoSpec : public IMaterial {
        public:
        static int32_t s_refCount;
        static CGxShader* s_vertexShaders[4];
        static CGxShader* s_pixelShader;

        static CMaterialWaterNoSpec* Create();

        virtual ~CMaterialWaterNoSpec();
        virtual void Release();
        virtual void Render(IEnvironment* environment, IGeomFactory* geomFactory, IWaveManager* waveManager, const C3Vector& cameraPos, const C44Matrix* transform, const CAaSphere* bounds, CMaterialSettings* settings);

        CMaterialWaterNoSpec();
    };

    class CMaterialWaterFFP : public IMaterial {
        public:
        static CMaterialWaterFFP* Create();

        virtual void Release();
        virtual void Render(IEnvironment* environment, IGeomFactory* geomFactory, IWaveManager* waveManager, const C3Vector& cameraPos, const C44Matrix* transform, const CAaSphere* bounds, CMaterialSettings* settings);
    };

    class CMaterialMagma : public IMaterial {
        public:
        static int32_t s_refCount;
        static CGxShader* s_vertexShader;
        static CGxShader* s_pixelShader;

        static CMaterialMagma* Create();

        virtual ~CMaterialMagma();
        virtual void Release();
        virtual void Render(IEnvironment* environment, IGeomFactory* geomFactory, IWaveManager* waveManager, const C3Vector& cameraPos, const C44Matrix* transform, const CAaSphere* bounds, CMaterialSettings* settings);

        CMaterialMagma();
    };

    class CMaterialMagmaFFP : public IMaterial {
        public:
        static CMaterialMagmaFFP* Create();

        virtual void Release();
        virtual void Render(IEnvironment* environment, IGeomFactory* geomFactory, IWaveManager* waveManager, const C3Vector& cameraPos, const C44Matrix* transform, const CAaSphere* bounds, CMaterialSettings* settings);
    };

    // HoT: the retail fel material (LiquidMaterial 13), shaders built in from Shaders/LiquidFel*.hlsl.
    class CMaterialFel : public IMaterial {
        public:
        static int32_t s_refCount;
        static CGxShader* s_vertexShader;
        static CGxShader* s_pixelShader;

        static CMaterialFel* Create();

        virtual ~CMaterialFel();
        virtual void Release();
        virtual void Render(IEnvironment* environment, IGeomFactory* geomFactory, IWaveManager* waveManager, const C3Vector& cameraPos, const C44Matrix* transform, const CAaSphere* bounds, CMaterialSettings* settings);

        CMaterialFel();
    };

    // HoT: the retail magma material (LiquidMaterial 2), shaders built in from Shaders/LiquidMagma*.hlsl.
    class CMaterialMagmaRetail : public IMaterial {
        public:
        static int32_t s_refCount;
        static CGxShader* s_vertexShader;
        static CGxShader* s_pixelShader;

        static CMaterialMagmaRetail* Create();

        virtual ~CMaterialMagmaRetail();
        virtual void Release();
        virtual void Render(IEnvironment* environment, IGeomFactory* geomFactory, IWaveManager* waveManager, const C3Vector& cameraPos, const C44Matrix* transform, const CAaSphere* bounds, CMaterialSettings* settings);

        CMaterialMagmaRetail();
    };

    // HoT: the retail liquid fog material (LiquidMaterial 10), shaders built in from Shaders/LiquidFog*.hlsl.
    class CMaterialFogRetail : public IMaterial {
        public:
        static int32_t s_refCount;
        static CGxShader* s_vertexShader;
        static CGxShader* s_pixelShader;

        static CMaterialFogRetail* Create();

        virtual ~CMaterialFogRetail();
        virtual void Release();
        virtual void Render(IEnvironment* environment, IGeomFactory* geomFactory, IWaveManager* waveManager, const C3Vector& cameraPos, const C44Matrix* transform, const CAaSphere* bounds, CMaterialSettings* settings);

        CMaterialFogRetail();
    };

    // HoT: the retail water and ocean material (LiquidMaterial 1), shaders built in from Shaders/LiquidWater*.hlsl.
    class CMaterialWaterRetail : public IMaterial {
        public:
        static int32_t s_refCount;
        static CGxShader* s_vertexShader;
        static CGxShader* s_pixelShader;

        static CMaterialWaterRetail* Create();

        virtual ~CMaterialWaterRetail();
        virtual void Release();
        virtual void Render(IEnvironment* environment, IGeomFactory* geomFactory, IWaveManager* waveManager, const C3Vector& cameraPos, const C44Matrix* transform, const CAaSphere* bounds, CMaterialSettings* settings);

        CMaterialWaterRetail();
    };

    // HoT: the retail ley line and void water material (LiquidMaterial 12), shaders built in from Shaders/LiquidLeyLine*.hlsl.
    class CMaterialLeyLineRetail : public IMaterial {
        public:
        static int32_t s_refCount;
        static CGxShader* s_vertexShader;
        static CGxShader* s_pixelShader;

        static CMaterialLeyLineRetail* Create();

        virtual ~CMaterialLeyLineRetail();
        virtual void Release();
        virtual void Render(IEnvironment* environment, IGeomFactory* geomFactory, IWaveManager* waveManager, const C3Vector& cameraPos, const C44Matrix* transform, const CAaSphere* bounds, CMaterialSettings* settings);

        CMaterialLeyLineRetail();
    };

    class IVertexData {
        public:
        /* 0004 */ uint32_t unused_0004;

        virtual ~IVertexData();
        virtual float GetHeight(uint32_t index) = 0;
        virtual uint8_t GetDepth(uint32_t index) = 0;
        virtual const uint16_t* GetTexCoord(uint32_t index) = 0;
    };

    class CChunkVertexData : public IVertexData {
        public:
        /* 0008 */ const uint8_t* m_data;
        /* 000C */ uint32_t m_format;

        virtual float GetHeight(uint32_t index);
        virtual uint8_t GetDepth(uint32_t index);
        virtual const uint16_t* GetTexCoord(uint32_t index);

        CChunkVertexData(const uint8_t* data, uint32_t format);
    };

    class CAreaData;

    class CInstanceVertexData : public IVertexData {
        public:
        /* 0008 */ const uint8_t* m_data;
        /* 000C */ const SMLiquidInstance* m_instance;
        /* 0010 */ uint32_t m_vertexCount;

        virtual float GetHeight(uint32_t index);
        virtual uint8_t GetDepth(uint32_t index);
        virtual const uint16_t* GetTexCoord(uint32_t index);

        CInstanceVertexData(const CAreaData* areaData, const SMLiquidInstance* instance);
    };

    class CAreaData {
        public:
        static uint8_t s_emptyTable[8];
        static uint8_t s_fullTable[8];
        static uint16_t s_defaultTexCoord[2];

        /* 0000 */ uint32_t unused_0000;
        /* 0004 */ const uint8_t* m_data;

        CAreaData(const void* data);
        void SetData(const void* data);
        bool HasData() const;
        const SMLiquidChunkDesc* GetChunkDesc(uint32_t x, uint32_t y) const;
        const SMLiquidInstance* GetInstanceDesc(const SMLiquidChunkDesc* chunk, uint32_t index) const;
        const uint8_t* GetFishableTable(const SMLiquidChunkDesc* chunk) const;
        const uint8_t* GetDeepTable(const SMLiquidChunkDesc* chunk) const;
        const uint8_t* GetExistsTable(const SMLiquidInstance* instance) const;
    };

    class CMaterialSettings {

        enum : uint32_t {
            INT_CNT = 4,
            FLOAT_CNT = 18,
            TEXTURE_CNT = 6,
            MAX_TEXNAME_LEN = 128,
        };

        public:
        /* 0000 */ char m_textureNames[TEXTURE_CNT][MAX_TEXNAME_LEN];
        /* 0300 */ CImVector m_colors[2];
        /* 0308 */ int32_t m_ints[INT_CNT];
        /* 0318 */ float m_floats[FLOAT_CNT];
        /* 0360 */ int32_t m_transparent;
        /* 0364 */ int32_t m_texturesReady[TEXTURE_CNT];
        /* 037C */ TSGrowableArray<CTexture*> m_textures[TEXTURE_CNT];
        /* 03DC */ TSGrowableArray<CTexture*> m_pendingTextures[TEXTURE_CNT];
        // HoT: set from LiquidType.db2 when a retail material renders this type.
        uint32_t m_modernMaterial = 0;
        uint32_t m_frameCounts[TEXTURE_CNT] = {};
        float m_coefficients[4] = {};

        CMaterialSettings();
        ~CMaterialSettings();
        void Destroy();
        float GetFloat(uint32_t index) const;
        int32_t GetInt(uint32_t index) const;
        CGxTex* GetTexture(uint32_t index, uint32_t period);
        CGxTex* GetTextureFrames(uint32_t index, uint32_t period, CGxTex** next, float* blend);
        void InitTexture();
    };

    class CInstance {
        public:
        static CInstance* Create();

        /* 0000 */ IMaterial* m_material;
        /* 0004 */ CMaterialSettings* m_settings;
        /* 0008 */ IGeomFactory* m_geomFactory;
        /* 000C */ IWaveManager* m_waveManager;
        /* 0010 */ IEnvironment* m_environment;
        /* 0014 */ C44Matrix m_transform;
        /* 0054 */ CAaSphere m_bounds;
        /* 0064 */ int32_t m_queued;
        /* 0068 */ int32_t m_refCount;
        uint32_t m_lastPrepMs;

        CInstance();
        void AddRef();
        void Purge();
        void Release();
    };

    class CRenderer {
        public:
        typedef int32_t (*DrawListSorter)(const void* a, const void* b);

        static DrawListSorter s_drawListSorter[2];

        static int32_t CompareOpaque(const void* a, const void* b);
        static int32_t CompareTransparent(const void* a, const void* b);

        /* 0000 */ TSGrowableArray<CInstance*> m_instances[2];

        ~CRenderer();
        void Draw(CInstance* instance);
        void Flush(const C3Vector& cameraPos, uint32_t pass);
        void Validate();
    };

    class CSettingsBank {
        public:
        static TSGrowableArray<CMaterialSettings*> s_settings;

        static void Destroy();
        static CMaterialSettings* GetSettings(uint32_t liquidType);
        static void ResetTextures();
        static bool UpdateRecord(CMaterialSettings* settings, uint32_t liquidType);
    };

    class CMaterialBank {
        public:
        static TSGrowableArray<IMaterial*> s_materials;

        static void Destroy();
        static IMaterial* GetMaterial(uint32_t liquidType);
    };

    extern CDataAllocator s_settingsAllocator;
    extern CDataAllocator s_instanceAllocator;
    extern CDataAllocator s_procWaterAllocator;
    extern CDataAllocator s_procWaterFFPAllocator;
    extern CDataAllocator s_waterAllocator;
    extern CDataAllocator s_waterNoSpecAllocator;
    extern CDataAllocator s_waterFFPAllocator;
    extern CDataAllocator s_magmaAllocator;
    extern CDataAllocator s_magmaFFPAllocator;
    extern CDataAllocator s_felAllocator;
    extern CDataAllocator s_magmaRetailAllocator;
    extern CDataAllocator s_fogRetailAllocator;
    extern CDataAllocator s_waterRetailAllocator;
    extern CDataAllocator s_leyLineRetailAllocator;
    extern float s_worldCoordScale;
    extern int32_t s_specularEnabled;
    extern IDatabase<LiquidMaterialRec>* s_liquidMaterialDB;
    extern IDatabase<LiquidTypeRec>* s_liquidTypeDB;
    extern char s_shaderPath[256];
    extern int32_t s_shadersEnabled;
    extern int32_t s_useCameraRelativeCoords;
    extern int32_t s_settingsBankRefCount;
    extern int32_t s_materialBankRefCount;

    extern uint8_t s_unk_D43B48[4];
    extern CTexture* s_unk_D43B4C;
    extern CTexture* s_unk_D43B50[32];
    extern CTexture* s_wmoWaterTex;
    extern CTexture* s_oceanDepthTex;
    extern CTexture* s_riverDepthTex;
    extern VSConstants s_vsConstants;
    extern VSWaveConstants s_vsWaveConstants;
    extern PSConstants s_psConstants;
    extern PSProcWaterConstants s_psProcWaterConstants;

    void CacheProceduralTextures();
    void ClearMaterials();
    void CreateProceduralTextures();
    void DestroyProceduralTextures();
    void ExtWaterDepthTexCallback(EGxTexCommand command, uint32_t width, uint32_t height, uint32_t depth, uint32_t mipLevel, void* userArg, uint32_t& texelStrideInBytes, const void*& texels);
    const char* GetShaderSuffix();
    const HoT::Liquid::ModernLiquidType* GetModernType(uint32_t liquidType);
    CGxShader* CreateBuiltInShader(EGxShTarget target, const char* name, const uint8_t* code, uint32_t size);
    // HoT: copies the scene depth (and the color when asked) once a frame for the retail liquids, see LiquidScene.cpp.
    void PrepareScene(bool wantColor);
    CGxTex* SceneDepth();
    CGxTex* SceneColor();
    C4Vector SceneConstants();
    void DestroyScene();
    C44Matrix* GetTexScrollMtx(const C2Vector& speed);
    int32_t Initialize(int32_t a1, float a2, int32_t a3, const char* a4, IDatabase<LiquidTypeRec>* liquidTypeDB, IDatabase<LiquidMaterialRec>* liquidMaterialDB);
    void InvalidateProceduralTextures();
    void InvalidateProceduralTexturesOnChange();
    void SetCircularWave(uint32_t index, const C2Vector& a2, const C2Vector& a3, float a4, float a5, float a6, float speed);
    void SetDirectionalWave(uint32_t index, const C2Vector& direction, float a3, float a4, float a5, float speed);
    void SetProcWaterLighting(const CM2Lighting& lighting);
    void SetProcWaterParams(float a1, float a2, float a3, float a4, float a5, float a6, float a7);
    void SetShaderConstants();
    void SetShaderLighting(const CM2Lighting& lighting);
    void SetShaderTransforms(const C3Vector& cameraPos, const C44Matrix& transform);
    void Shutdown();
    void UpdateProceduralTextures();
    void SetShadersEnabled(int32_t enabled);
    void SetSpecularEnabled(int32_t enabled);
    int32_t UseCameraRelativeCoords();
    void WmoWaterTexCallback(EGxTexCommand command, uint32_t width, uint32_t height, uint32_t depth, uint32_t mipLevel, void* userArg, uint32_t& texelStrideInBytes, const void*& texels);
    float WorldCoordScale();
}

// INLINED
inline Liquid::IVertexData::~IVertexData() {
}

#endif
