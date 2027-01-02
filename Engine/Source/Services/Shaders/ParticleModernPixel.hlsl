// HoT: the pixel half of the modern (MD21) particle path. COMBINE 0 is Particle_Mod, 1 is 2ColorTex_3AlphaTex, 2 is 3ColorTex_3AlphaTex, 3 is Refraction.

#ifndef COMBINE
#define COMBINE 0
#endif

sampler2D s_tex0 : register(s0);
sampler2D s_tex1 : register(s1);
sampler2D s_tex2 : register(s2);

// fog color in xyz, alpha test in w
float4 c_fogAlphaTest : register(c32);
// color multiplier in x, alpha multiplier in y, texture alpha scale in z, alpha key reference in w
float4 c_multipliers : register(c33);

// layer scales in xy, layer projection modes in zw (0 corner, 1 polar, 2 fisheye, 3 scaled corner)
float4 c_layerModes : register(c34);

// refraction: 1 / scene width and height in xy, index of refraction in z
float4 c_refraction : register(c35);
// refraction: the projection x and y scales that turn a bent view ray into a screen offset
float4 c_refractionScale : register(c36);

struct PsIn {
    float4 color : COLOR0;
    float2 texCoord : TEXCOORD0;
    float4 layers : TEXCOORD1;
    float4 cutoffFog : TEXCOORD2;
    float depth : TEXCOORD3;
#if COMBINE == 3
    float2 screen : VPOS;
#endif
};

// The retail TXAC layer projection, computed for every mode and selected so the gradients stay outside flow control.
float2 LayerUv(float2 corner, float scale, float mode, float2 position) {
    float2 p = corner - 0.5;
    float2 polar = float2(atan2(p.y, p.x) * 0.15915494 + 0.5, length(p));
    float2 q = frac(corner) - 0.5;
    float radius = asin(saturate(2.0 * length(q))) * 0.63661977;
    float angle = atan2(q.y, q.x);
    float2 fisheye = radius * float2(cos(angle), sin(angle));
    float2 warped = mode == 1.0 ? polar : (mode == 2.0 ? fisheye : corner);
    return mode == 0.0 ? corner : warped * scale + position;
}

#if COMBINE == 3
// Retail writes a red distortion height from one texture read through all three layer uvs, then bends the scene copy through its gradient.
float4 main(PsIn input) : COLOR {
    float2 corner = input.cutoffFog.zw;
    float2 uv1 = LayerUv(corner, c_layerModes.x, 3.0, input.layers.xy);
    float2 uv2 = LayerUv(corner, c_layerModes.y, 3.0, input.layers.zw);
    float k = tex2D(s_tex0, input.texCoord).r * tex2D(s_tex0, uv1).g * tex2D(s_tex0, uv2).b * 4.0;
    k *= 1.0 - saturate(input.depth * 0.01);

    float mask = saturate(k * input.color.a);
    clip(mask - 1.0 / 255.0);

    float strength = k * input.color.r;
    float height = strength > 0.5 ? 0.5 / strength : 2.0 * strength;
    float3 normal = normalize(float3(-2.0 * ddx(height), 2.0 * ddy(height), 1.0));
    float3 bent = refract(float3(0.0, 0.0, -1.0), normal, c_refraction.z);
    float2 offset = bent.z < -0.0001 ? bent.xy * c_refractionScale.xy / -bent.z : float2(0.0, 0.0);

    float2 screenUv = (input.screen + 0.5) * c_refraction.xy;
    float3 scene = tex2Dlod(s_tex1, float4(screenUv + offset, 0.0, 0.0)).rgb;
    return float4(scene, mask);
}
#else
float4 main(PsIn input) : COLOR {
    float4 tex0 = tex2D(s_tex0, input.texCoord);

#if COMBINE == 0
    float texAlpha = tex0.a;
    float4 color = tex0 * input.color;
#else
    float2 corner = input.cutoffFog.zw;
    float2 uv1 = LayerUv(corner, c_layerModes.x, c_layerModes.z, input.layers.xy);
    float2 uv2 = LayerUv(corner, c_layerModes.y, c_layerModes.w, input.layers.zw);
    bool warp1 = c_layerModes.z == 1.0 || c_layerModes.z == 2.0;
    bool warp2 = c_layerModes.w == 1.0 || c_layerModes.w == 2.0;
    float4 tex1 = tex2Dgrad(s_tex1, uv1, warp1 ? ddx(corner) : ddx(uv1), warp1 ? ddy(corner) : ddy(uv1));
    float4 tex2 = tex2Dgrad(s_tex2, uv2, warp2 ? ddx(corner) : ddx(uv2), warp2 ? ddy(corner) : ddy(uv2));
#if COMBINE == 1
    float3 rgb = tex0.rgb * tex1.rgb;
#else
    float3 rgb = tex0.rgb * tex1.rgb * tex2.rgb;
#endif
    float texAlpha = tex0.a * tex1.a * tex2.a;
    float4 color = float4(rgb * input.color.rgb, texAlpha * input.color.a);
#endif

    // Retail tests the alpha key and the cutoff on the texture alpha, before vertex alpha.
    clip(texAlpha * c_multipliers.z - c_multipliers.w);
    clip(texAlpha - input.cutoffFog.x);

    color.rgb *= c_multipliers.x;
    color.a *= c_multipliers.y;
    clip(color.a - c_fogAlphaTest.w);

    color.rgb = lerp(c_fogAlphaTest.rgb, color.rgb, input.cutoffFog.y);
    return color;
}
#endif
