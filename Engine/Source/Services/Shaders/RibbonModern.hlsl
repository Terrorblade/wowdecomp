// HoT: modern (MD21) ribbons that list more textures than materials draw the extra textures as layers of one pass.
// vs_main takes the stock CGxVertexPCT stream with the Particle.wfx constant layout, ps_main multiplies LAYERS textures.

#ifndef LAYERS
#define LAYERS 3
#endif

float4 c_proj[4] : register(c2);
float4 c_texMtx[2] : register(c6);
float4 c_fog : register(c30);
float4 c_worldView[3] : register(c31);
// layer 1 and layer 2 texture matrices, two rows each, packed like CShaderEffect::SetTexMtx
float4 c_layerMtx[4] : register(c36);

sampler2D s_tex0 : register(s0);
sampler2D s_tex1 : register(s1);
sampler2D s_tex2 : register(s2);

// fog color in xyz, alpha test in w
float4 c_fogAlphaTest : register(c32);
// color multiplier in x, alpha multiplier in y
float4 c_multipliers : register(c33);

struct VsIn {
    float3 position : POSITION;
    float4 color : COLOR0;
    float2 texCoord : TEXCOORD0;
};

struct VsOut {
    float4 position : POSITION;
    float4 color : COLOR0;
    float2 texCoord : TEXCOORD0;
    float4 layers : TEXCOORD1;
    float fog : TEXCOORD2;
};

struct PsIn {
    float4 color : COLOR0;
    float2 texCoord : TEXCOORD0;
    float4 layers : TEXCOORD1;
    float fog : TEXCOORD2;
};

VsOut vs_main(VsIn input) {
    VsOut output;

    float4 local = float4(input.position, 1.0f);
    float4 p = float4(dot(c_worldView[0], local), dot(c_worldView[1], local), dot(c_worldView[2], local), 1.0f);

    output.position = float4(dot(c_proj[0], p), dot(c_proj[1], p), dot(c_proj[2], p), dot(c_proj[3], p));
    output.fog = min(pow(max(p.z * c_fog.x + c_fog.y, 0.0f), c_fog.z), 1.0f);

    float3 uv = float3(input.texCoord, 1.0f);
    output.texCoord = float2(dot(c_texMtx[0].xyw, uv), dot(c_texMtx[1].xyw, uv));
    output.layers = float4(dot(c_layerMtx[0].xyw, uv), dot(c_layerMtx[1].xyw, uv), dot(c_layerMtx[2].xyw, uv), dot(c_layerMtx[3].xyw, uv));
    output.color = input.color;

    return output;
}

float4 ps_main(PsIn input) : COLOR {
    float4 tex = tex2D(s_tex0, input.texCoord) * tex2D(s_tex1, input.layers.xy);
#if LAYERS >= 3
    tex *= tex2D(s_tex2, input.layers.zw);
#endif

    float4 color = tex * input.color;
    color.rgb *= c_multipliers.x;
    color.a *= c_multipliers.y;
    clip(color.a - c_fogAlphaTest.w);

    color.rgb = lerp(c_fogAlphaTest.rgb, color.rgb, input.fog);
    return color;
}
