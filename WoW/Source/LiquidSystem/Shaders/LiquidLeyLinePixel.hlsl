// Retail ley line and void water pixel half (LiquidMaterial 12, procleyline above, high quality), falling back to alpha
// blending without the scene color and to the height above the terrain without the scene depth.

sampler2D s_detail0 : register(s0);
sampler2D s_detail1 : register(s1);
sampler2D s_normals : register(s2);
sampler2D s_sceneColor : register(s3);
sampler2D s_sceneDepth : register(s4);

float4 c_baseColor : register(c0);
float4 c_flags : register(c1);
float4 c_fog : register(c2);
float4 c_fogColor : register(c3);
float4 c_scene : register(c4);

struct PsIn {
    float4 uvCoarse : TEXCOORD0;
    float4 uvFine : TEXCOORD1;
    float4 uvDetail : TEXCOORD2;
    float4 worldRel : TEXCOORD3;
    float2 gapDepth : TEXCOORD4;
    float2 vpos : VPOS;
};

float SceneViewDepth(float2 uv) {
    float stored = tex2Dlod(s_sceneDepth, float4(uv, 0.0f, 0.0f)).r;
    return c_scene.w / (stored - c_scene.z);
}

float2 BumpPair(float2 a, float2 b) {
    return tex2D(s_normals, a).rg + tex2D(s_normals, b).rg - 1.0f;
}

float4 main(PsIn IN) : COLOR {
    float hasColor = c_flags.y;
    float hasDepth = c_flags.z;
    float dist = length(IN.worldRel.xyz);
    float3 view = IN.worldRel.xyz / dist;
    float viewDepth = IN.gapDepth.y;
    float2 screenUv = (IN.vpos + 0.5f) * c_scene.xy;

    float height = max(-IN.worldRel.z, 0.01f);
    float terrainThick = IN.gapDepth.x < -0.25f ? 1000.0f : IN.gapDepth.x * viewDepth / height;
    terrainThick = c_flags.w > 0.5f ? terrainThick : 1000.0f;
    float thick = hasDepth > 0.5f ? SceneViewDepth(screenUv) - viewDepth : terrainThick;

    float2 coarse = BumpPair(IN.uvCoarse.xy, IN.uvCoarse.zw);
    float2 fine = BumpPair(IN.uvFine.xy, IN.uvFine.zw) * 1.4f;
    float2 bump = lerp(fine, coarse * 2.0f, min(dist * 0.001f + 0.2f, 1.0f));
    float3 bumpNormal = normalize(float3(bump * c_flags.x, 1.0f));
    float3 normal = normalize(float3(bumpNormal.xy, 1.0f));
    normal.z = IN.worldRel.z > 0.0f ? -normal.z : normal.z;

    float fresnel = 1.0f - saturate(dot(-view, normal));

    float4 detail0 = tex2D(s_detail0, abs(bumpNormal.xy * 0.03f) + IN.uvDetail.xy);
    float4 detail1 = tex2D(s_detail1, abs(bumpNormal.xy * 0.03f) + IN.uvDetail.zw);
    float3 color = detail0.rgb * detail0.a * detail1.rgb * detail1.a * 4.0f + c_baseColor.rgb;

    // Refraction only bends toward scene that lies behind the surface.
    float refractStrength = saturate((1.2f - fresnel * fresnel) * thick / viewDepth * 100.0f);
    float2 refractOffset = normal.xy * 0.1f * refractStrength;
    float behind = hasDepth > 0.5f ? (SceneViewDepth(screenUv + refractOffset) > viewDepth ? 1.0f : 0.0f) : 1.0f;
    float3 refracted = tex2Dlod(s_sceneColor, float4(screenUv + refractOffset * behind, 0.0f, 0.0f)).rgb;
    color = hasColor > 0.5f ? lerp(refracted, color, 0.5f) : color;

    float fog = saturate(dist * c_fog.x + c_fog.y);
    color = lerp(c_fogColor.rgb, color, fog);

    float alpha = IN.worldRel.w * (hasColor > 0.5f ? 1.0f : 0.5f);
    return float4(color, alpha);
}
