// HoT: the stock Terrain1 and Terrain3 pixel shaders with retail's height weighted layer blend, built per LAYERS, SHADOW and PCF.

#ifndef LAYERS
#define LAYERS 4
#endif

#ifndef SHADOW
#define SHADOW 0
#endif

#ifndef PCF
#define PCF 0
#endif

sampler2D s_layer0 : register(s0);
sampler2D s_layer1 : register(s1);

#if LAYERS >= 3
sampler2D s_layer2 : register(s2);
#endif

#if LAYERS >= 4
sampler2D s_layer3 : register(s3);
#endif

#if LAYERS == 2
sampler2D s_alpha : register(s2);
#elif LAYERS == 3
sampler2D s_alpha : register(s3);
#else
sampler2D s_alpha : register(s4);
#endif

#if SHADOW >= 1
sampler2D s_shadow0 : register(s5);
#endif

#if SHADOW >= 2
sampler2D s_shadow1 : register(s6);
sampler2D s_shadow2 : register(s7);
sampler2D s_shadow3 : register(s8);
#endif

sampler2D s_height0 : register(s9);
sampler2D s_height1 : register(s10);

#if LAYERS >= 3
sampler2D s_height2 : register(s11);
#endif

#if LAYERS >= 4
sampler2D s_height3 : register(s12);
#endif

float4 c_fogColor : register(c2);
float4 c_shadowOffsets[8] : register(c3);
float4 c_heightScale : register(c11);
float4 c_heightOffset : register(c12);

struct PS_INPUT {
    float3 color : COLOR0;
    float3 specular : COLOR1;
#if SHADOW == 0
    float2 uv0 : TEXCOORD0;
    float2 uv1 : TEXCOORD1;
#if LAYERS >= 3
    float2 uv2 : TEXCOORD2;
#endif
#if LAYERS >= 4
    float2 uv3 : TEXCOORD3;
#endif
#if LAYERS == 2
    float2 alphaUv : TEXCOORD2;
#elif LAYERS == 3
    float2 alphaUv : TEXCOORD3;
#else
    float2 alphaUv : TEXCOORD4;
#endif
#else
    float2 uv0 : TEXCOORD0;
    float4 pack1 : TEXCOORD1;
#if LAYERS >= 3
    float4 pack2 : TEXCOORD2;
#endif
#if SHADOW == 1
    float3 shadow0 : TEXCOORD4;
#else
    float4 shadow0 : TEXCOORD4;
    float4 shadow1 : TEXCOORD5;
    float4 shadow2 : TEXCOORD6;
#endif
#endif
    float fog : FOG;
};

float ShadowTap(sampler2D map, float2 uv, float depth) {
#if PCF
    return tex2Dlod(map, float4(uv, depth, 0.0f)).x;
#else
    return tex2Dlod(map, float4(uv, 0.0f, 0.0f)).x - depth >= 0.0f ? 1.0f : 0.0f;
#endif
}

float Shadow5(sampler2D map, float2 coord, float depth) {
    float2 uv = coord * 0.5f + 0.5f;
    float sum = ShadowTap(map, uv, depth);
    sum += ShadowTap(map, uv + c_shadowOffsets[0].xy, depth);
    sum += ShadowTap(map, uv + c_shadowOffsets[2].xy, depth);
    sum += ShadowTap(map, uv + c_shadowOffsets[4].xy, depth);
    sum += ShadowTap(map, uv + c_shadowOffsets[6].xy, depth);
    return sum * 0.2f;
}

#if SHADOW == 3
float Shadow9(sampler2D map, float2 coord, float depth) {
    float2 uv = coord * 0.5f + 0.5f;
    float sum = ShadowTap(map, uv, depth);

    [unroll]
    for (int i = 0; i < 8; i++) {
        sum += ShadowTap(map, uv + c_shadowOffsets[i].xy, depth);
    }

    return sum * (1.0f / 9.0f);
}
#endif

float EdgeFade(float2 coord) {
    return saturate(max(abs(coord.x), abs(coord.y)) * -3.4482758f + 3.41379309f);
}

float FarFade(float2 coord) {
    return saturate(max(abs(coord.x), abs(coord.y)) * -11.1111107f + 11.0f);
}

float4 main(PS_INPUT input) : COLOR0 {
#if SHADOW == 0
    float2 uv0 = input.uv0;
    float2 uv1 = input.uv1;
#if LAYERS >= 3
    float2 uv2 = input.uv2;
#endif
#if LAYERS >= 4
    float2 uv3 = input.uv3;
#endif
    float2 alphaUv = input.alphaUv;
#else
    float2 uv0 = input.uv0;
    float2 uv1 = input.pack1.xy;
#if LAYERS == 2
    float2 alphaUv = input.pack1.wz;
#else
    float2 uv2 = input.pack1.wz;
#if LAYERS == 3
    float2 alphaUv = input.pack2.xy;
#else
    float2 uv3 = input.pack2.xy;
    float2 alphaUv = input.pack2.wz;
#endif
#endif
#endif

    float4 alpha = tex2D(s_alpha, alphaUv);
    float4 weights = float4(1.0f - saturate(dot(alpha.xyz, 1.0f)), alpha.x, alpha.y, alpha.z);

    float4 heights = float4(tex2D(s_height0, uv0).w, tex2D(s_height1, uv1).w, 0.0f, 0.0f);
#if LAYERS >= 3
    heights.z = tex2D(s_height2, uv2).w;
#endif
#if LAYERS >= 4
    heights.w = tex2D(s_height3, uv3).w;
#endif

    float4 blend = weights * (heights * c_heightScale + c_heightOffset);
#if LAYERS < 4
    blend.w = 0.0f;
#endif
#if LAYERS < 3
    blend.z = 0.0f;
#endif

    float highest = max(max(max(blend.x, blend.y), max(blend.z, blend.w)), 0.0f);
    blend *= 1.0f - saturate(highest - blend);
    blend /= max(dot(blend, 1.0f), 0.00001f);

    float4 color = tex2D(s_layer0, uv0) * blend.x + tex2D(s_layer1, uv1) * blend.y;
#if LAYERS >= 3
    color += tex2D(s_layer2, uv2) * blend.z;
#endif
#if LAYERS >= 4
    color += tex2D(s_layer3, uv3) * blend.w;
#endif

#if SHADOW == 0
    float shadow = alpha.w;
#elif SHADOW == 1
    float shadow = alpha.w;
    float fade = EdgeFade(input.shadow0.xy);

    [branch]
    if (fade > 0.0f) {
        shadow = min(fade * (Shadow5(s_shadow0, input.shadow0.xy, input.shadow0.z) - 1.0f) + 1.0f, alpha.w);
    }
#else
    float fade = EdgeFade(input.shadow0.xy);
    float shadow;

#if SHADOW == 2
    float nearShadow = 1.0f;

    [branch]
    if (fade > 0.0f) {
        nearShadow = fade * (Shadow5(s_shadow0, input.shadow0.xy, input.shadow0.z) - 1.0f) + 1.0f;
    }

    [branch]
    if (max(abs(input.shadow1.x), abs(input.shadow1.y)) < 1.0f) {
        shadow = Shadow5(s_shadow1, input.shadow1.xy, input.shadow1.z);
    } else if (max(abs(input.shadow2.x), abs(input.shadow2.y)) < 1.0f) {
        shadow = Shadow5(s_shadow2, input.shadow2.xy, input.shadow2.z);
    } else {
        float2 farCoord = float2(input.shadow0.w, input.shadow1.w);
        shadow = FarFade(farCoord) * (Shadow5(s_shadow3, farCoord, input.shadow2.w) - 1.0f) + 1.0f;
    }

    shadow = min(shadow, nearShadow);
#else
    [branch]
    if (fade > 0.0f) {
        shadow = Shadow9(s_shadow0, input.shadow0.xy, input.shadow0.z);
    } else if (max(abs(input.shadow1.x), abs(input.shadow1.y)) < 1.0f) {
        shadow = Shadow5(s_shadow1, input.shadow1.xy, input.shadow1.z);
    } else if (max(abs(input.shadow2.x), abs(input.shadow2.y)) < 1.0f) {
        shadow = Shadow5(s_shadow2, input.shadow2.xy, input.shadow2.z);
    } else {
        float2 farCoord = float2(input.shadow0.w, input.shadow1.w);
        shadow = FarFade(farCoord) * (Shadow5(s_shadow3, farCoord, input.shadow2.w) - 1.0f) + 1.0f;
    }
#endif
#endif

    float3 lit = color.xyz * (shadow * 0.3f + 0.7f) * input.color * 2.0f + color.w * input.specular * shadow;
    return float4(input.fog * (lit - c_fogColor.xyz) + c_fogColor.xyz, 1.0f);
}
