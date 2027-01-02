// Retail fel liquid (LiquidMaterial 13), pixel half. The normal frames are BC5 transcoded to DXT5, x in alpha and y in green.

sampler2D s_deep : register(s0);
sampler2D s_shallow : register(s1);
sampler2D s_specular : register(s2);
sampler2D s_shore : register(s3);
sampler2D s_emissive : register(s4);
sampler2D s_normalA : register(s5);
sampler2D s_normalB : register(s6);
sampler2D s_sceneDepth : register(s7);

float4 c_toSun : register(c0);
float4 c_ambient : register(c1);
float4 c_diffuse : register(c2);
float4 c_specular : register(c3);
float4 c_fogColor : register(c4);
float4 c_params0 : register(c5);
float4 c_params1 : register(c6);
float4 c_sceneParams : register(c7);
float4 c_fog : register(c8);
float4 c_shoreView : register(c9);
float4 c_shoreParams : register(c10);
float4 c_scene : register(c11);

struct PsIn {
    float4 uv01 : TEXCOORD0;
    float4 uv23 : TEXCOORD1;
    float4 uv4Raw : TEXCOORD2;
    float4 eyeDepth : TEXCOORD3;
    float2 gapDepth : TEXCOORD4;
    float2 vpos : VPOS;
};

// Retail fades the shore over the scene depth behind the surface. Without the scene copy the gap comes from
// the height above the terrain stretched along the view ray, which is exact over flat ground.
float ShoreFactor(PsIn IN) {
    float viewDepth = abs(dot(IN.eyeDepth.xyz, c_shoreView.xyz));
    float height = max(-IN.eyeDepth.z, 0.01f);
    float terrainGap = IN.gapDepth.x * viewDepth / height;
    float terrainShore = saturate(terrainGap * c_shoreView.w);

    // Far below the terrain means a hole or a cave, where the real floor is a WMO the gap cannot see.
    terrainShore = IN.gapDepth.x < c_shoreParams.y ? 1.0f : terrainShore;

    float stored = tex2Dlod(s_sceneDepth, float4((IN.vpos + 0.5f) * c_scene.xy, 0.0f, 0.0f)).r;
    float sceneGap = c_scene.w / (stored - c_scene.z) - IN.gapDepth.y;
    float shore = c_sceneParams.x > 0.5f ? saturate(sceneGap * c_shoreView.w) : terrainShore;
    return lerp(1.0f, shore, c_shoreParams.x);
}

float3 UnpackNormal(float4 texel) {
    float2 xy = texel.ag;
    return float3(xy, sqrt(saturate(1.0f - dot(xy, xy))));
}

float4 main(PsIn IN) : COLOR {
    float selfLit = c_params0.x;
    float shallowBlend = c_params0.z;
    float distortion = c_params0.w;
    float frameBlend = c_params1.x;
    float normalDepth = c_params1.y;
    float emissiveDepth = c_params1.z;
    float clampBlend = c_params1.w;

    float depth = saturate(IN.eyeDepth.w);

    float3 normal = lerp(UnpackNormal(tex2D(s_normalA, IN.uv23.xy)), UnpackNormal(tex2D(s_normalB, IN.uv23.xy)), frameBlend);
    normal = normal * 2.0f - 1.0f;
    normal = lerp(normal, float3(0.0f, 0.0f, 1.0f), 1.0f - depth * normalDepth);

    float2 offset = normal.xy * distortion;
    float3 deep = tex2D(s_deep, IN.uv01.xy + offset).rgb;
    float3 shallow = tex2D(s_shallow, IN.uv01.zw + offset).rgb;
    float blend = 1.0f - depth * shallowBlend;
    blend = clampBlend > 0.5f ? saturate(blend) : blend;
    float3 color = lerp(deep, shallow, blend);

    float3 light = c_diffuse.rgb * saturate(dot(c_toSun.xyz, normal)) + c_ambient.rgb;
    color = lerp(light * color, color, selfLit);

    float3 toEye = -normalize(IN.eyeDepth.xyz);
    float3 halfVector = normalize(c_toSun.xyz + toEye);
    float specular = pow(saturate(dot(halfVector, normal)), c_toSun.w);
    float4 specularMask = tex2D(s_specular, IN.uv4Raw.zw + offset);
    color += c_specular.rgb * specularMask.rgb * specularMask.a * specular;

    float4 emissiveA = tex2D(s_emissive, IN.uv23.zw + offset);
    float4 emissiveB = tex2D(s_emissive, IN.uv4Raw.xy + offset);
    color += (emissiveA.rgb + emissiveB.rgb) * emissiveA.a * emissiveB.a * depth * emissiveDepth;

    // The classic liquid fog line taken per pixel, clamping it per vertex snapped whole triangles to the fog color.
    float fog = saturate(length(IN.eyeDepth.xyz) * c_fog.x + c_fog.y);
    color = lerp(c_fogColor.rgb, color, fog);

    // Retail shore strip, darkened toward the waterline and faded out where the liquid meets the ground.
    float shore = ShoreFactor(IN);
    float4 shoreTexel = tex2Dlod(s_shore, float4(IN.uv01.z, clamp(1.0f - shore, c_shoreParams.z, c_shoreParams.w), 0.0f, 0.0f));
    shoreTexel = c_shoreParams.x > 0.5f ? shoreTexel : float4(1.0f, 1.0f, 1.0f, 1.0f);
    color = lerp(shoreTexel.rgb, color, shore * shoreTexel.a);

    return float4(color, shoreTexel.a);
}
