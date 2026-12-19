// HoT: the pixel half of the modern (MD21) particle path. COMBINE 0 is Particle_Mod, 1 is 2ColorTex_3AlphaTex, 2 is 3ColorTex_3AlphaTex.

#ifndef COMBINE
#define COMBINE 0
#endif

sampler2D s_tex0 : register(s0);
sampler2D s_tex1 : register(s1);
sampler2D s_tex2 : register(s2);

// fog color in xyz, alpha test in w
float4 c_fogAlphaTest : register(c32);
// color multiplier in x, alpha multiplier in y
float4 c_multipliers : register(c33);

struct PsIn {
    float4 color : COLOR0;
    float2 texCoord : TEXCOORD0;
    float4 layers : TEXCOORD1;
    float2 cutoffFog : TEXCOORD2;
};

float4 main(PsIn input) : COLOR {
    float4 tex0 = tex2D(s_tex0, input.texCoord);
    clip(tex0.a - c_fogAlphaTest.w);

#if COMBINE == 0
    float4 color = tex0 * input.color;
#else
    float4 tex1 = tex2D(s_tex1, input.layers.xy);
    float4 tex2 = tex2D(s_tex2, input.layers.zw);
#if COMBINE == 1
    float3 rgb = tex0.rgb * tex1.rgb;
#else
    float3 rgb = tex0.rgb * tex1.rgb * tex2.rgb;
#endif
    float4 color = float4(rgb * input.color.rgb, tex0.a * tex1.a * tex2.a * input.color.a);
#endif

    color.rgb *= c_multipliers.x;
    color.a *= c_multipliers.y;
    clip(color.a - c_fogAlphaTest.w);
    clip(color.a - input.cutoffFog.x);

    color.rgb = lerp(c_fogAlphaTest.rgb, color.rgb, input.cutoffFog.y);
    return color;
}
