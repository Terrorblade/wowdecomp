// Retail magma liquid (LiquidMaterial 2), pixel half. Unlit: three layers over a base color, weighted by an animated noise volume.
// The volume is 16 slices of 128x128 stacked into one 128x2048 texture, the same layout retail reads from xtextures\fx\noise.blob.

sampler2D s_layer0 : register(s0);
sampler2D s_layer1 : register(s1);
sampler2D s_layer2 : register(s2);
sampler2D s_noise : register(s3);
sampler2D s_sceneDepth : register(s7);

float4 c_baseColor : register(c0);
float4 c_noiseSlices : register(c1);
float4 c_fogColor : register(c2);
float4 c_fog : register(c3);
float4 c_terrainView : register(c4);
float4 c_terrainBand : register(c5);
float4 c_scene : register(c6);

struct PsIn {
    float4 sineNoiseA : TEXCOORD0;
    float4 noiseBLayer0 : TEXCOORD1;
    float4 layer12 : TEXCOORD2;
    float4 eye : TEXCOORD3;
    float viewDepth : TEXCOORD4;
    float2 vpos : VPOS;
};

// Wrap v inside one slice by hand. The gradients come from the unwrapped uv so the wrap seam does not drop to the smallest mip.
float3 SampleNoise(float2 uv) {
    float2 scaled = float2(uv.x, uv.y * 0.0625f);
    float2 dx = ddx(scaled);
    float2 dy = ddy(scaled);
    float v = frac(uv.y) * 0.0625f;
    float3 a = tex2Dgrad(s_noise, float2(uv.x, v + c_noiseSlices.x), dx, dy).rgb;
    float3 b = tex2Dgrad(s_noise, float2(uv.x, v + c_noiseSlices.y), dx, dy).rgb;
    return lerp(a, b, c_noiseSlices.z);
}

// Lava lying within a few depth buffer steps of the ground fights it, there the ground is drawn instead.
// The gap comes from the scene depth copy, or without one from the height above the terrain along the view ray.
void ClipTerrainFight(PsIn IN) {
    float viewDepth = abs(dot(IN.eye.xyz, c_terrainView.xyz));
    float height = max(-IN.eye.z, 0.01f);
    float terrainGap = IN.eye.w * viewDepth / height;
    float stored = tex2Dlod(s_sceneDepth, float4((IN.vpos + 0.5f) * c_scene.xy, 0.0f, 0.0f)).r;
    float sceneGap = c_scene.w / (stored - c_scene.z) - IN.viewDepth;
    float gap = c_terrainBand.z > 0.5f ? sceneGap : terrainGap;
    float band = viewDepth * viewDepth * c_terrainBand.x + c_terrainBand.y;
    clip(c_terrainView.w > 0.5f && abs(gap) < band ? -1.0f : 1.0f);
}

float4 main(PsIn IN) : COLOR {
    ClipTerrainFight(IN);

    float2 p = IN.sineNoiseA.xy;
    float wave = (cos(p.x) + sin(p.y)) * 0.5f;
    wave += (cos(p.x * 2.0f) + sin(p.y * 2.0f)) * 0.5f;
    wave += (cos(p.x * 3.0f) + sin(p.y * 3.0f)) * 0.5f;
    wave = wave * 0.3f * 0.5f + 0.5f;

    float3 weights = lerp(SampleNoise(IN.sineNoiseA.zw), SampleNoise(IN.noiseBLayer0.xy), wave);

    float4 layer0 = tex2D(s_layer0, IN.noiseBLayer0.zw);
    float4 layer1 = tex2D(s_layer1, IN.layer12.xy);
    float4 layer2 = tex2D(s_layer2, IN.layer12.zw);

    float3 color = c_baseColor.rgb;
    color = lerp(color, layer0.rgb, weights.x);
    color = lerp(color, layer1.rgb, layer1.a * weights.y);
    color = lerp(color, layer2.rgb, layer2.a * weights.z);

    float fog = saturate(length(IN.eye.xyz) * c_fog.x + c_fog.y);
    color = lerp(c_fogColor.rgb, color, fog);

    return float4(color, 1.0f);
}
