// Retail water and ocean pixel half (LiquidMaterial 1, procwater above, high quality), falling back to alpha blending
// without the scene color and to the height above the terrain without the scene depth.

sampler2D s_sceneColor : register(s0);
sampler2D s_sceneDepth : register(s1);
sampler2D s_normals : register(s2);
sampler2D s_foam : register(s3);

float4 c_toSun : register(c0);
float4 c_ambient : register(c1);
float4 c_diffuse : register(c2);
float4 c_specular : register(c3);
float4 c_closeColor : register(c4);
float4 c_farColor : register(c5);
float4 c_skyColor : register(c6);
float4 c_surface : register(c7);
float4 c_flags : register(c8);
float4 c_fog : register(c9);
float4 c_fogColor : register(c10);
float4 c_scene : register(c11);
float4 c_reflectViewProj[4] : register(c12);

struct PsIn {
    float4 uvCoarse : TEXCOORD0;
    float4 uvFine : TEXCOORD1;
    float4 foamUv : TEXCOORD2;
    float4 worldRel : TEXCOORD3;
    float2 gapDepth : TEXCOORD4;
    float4 color : COLOR0;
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

    // Scene depth behind the surface, or the height above the terrain stretched along the view ray.
    float height = max(-IN.worldRel.z, 0.01f);
    float terrainThick = IN.gapDepth.x < -0.25f ? 1000.0f : IN.gapDepth.x * viewDepth / height;
    terrainThick = c_flags.w > 0.5f ? terrainThick : 1000.0f;
    float thick = hasDepth > 0.5f ? SceneViewDepth(screenUv) - viewDepth : terrainThick;
    float depthRatio = thick / viewDepth;

    float2 coarse = BumpPair(IN.uvCoarse.xy, IN.uvCoarse.zw);
    float2 fine = BumpPair(IN.uvFine.xy, IN.uvFine.zw) * 1.4f;
    float farBlend = min(dist * 0.001f + 0.2f, 1.0f);
    float2 bump = lerp(fine, coarse * 2.0f, farBlend);
    float3 bumpNormal = normalize(float3(bump * c_surface.x, 1.0f));
    float3 normal = normalize(float3(bumpNormal.xy * c_surface.y, 1.0f));
    // From under the surface the waves face the camera the other way.
    normal.z = IN.worldRel.z > 0.0f ? -normal.z : normal.z;

    float fresnel = 1.0f - saturate(dot(-view, normal));
    float fresnel2 = fresnel * fresnel;

    float3 light = (c_diffuse.rgb * saturate(c_toSun.z) + c_ambient.rgb) * IN.color.rgb;
    float4 water = lerp(c_closeColor, c_farColor, abs(bumpNormal.y * 0.1f) + IN.worldRel.w);
    float3 lit = light * water.rgb;

    // Screen space reflection of the scene copy, faded toward the screen edges and to the sky color off screen.
    float3 reflected = reflect(view, normal);
    float3 reflectPos = reflected * 128.0f + IN.worldRel.xyz;
    float4 clip = reflectPos.x * c_reflectViewProj[0] + reflectPos.y * c_reflectViewProj[1] + reflectPos.z * c_reflectViewProj[2] + c_reflectViewProj[3];
    float2 ndc = clip.xy / max(clip.w, 0.001f);
    float2 ndc2 = ndc * ndc;
    float screenFade = max(1.0f - ndc2.x * ndc2.x, 0.0f) * saturate(1.0f - ndc2.y * ndc2.y);
    float reflectFade = max(0.75f - reflected.z * reflected.z, 0.0f) * 1.333333f * screenFade * hasColor * (clip.w > 0.0f ? 1.0f : 0.0f);
    float3 sceneReflection = tex2Dlod(s_sceneColor, float4(ndc * float2(0.5f, -0.5f) + 0.5f, 0.0f, 0.0f)).rgb;
    float3 reflection = lerp(c_skyColor.rgb, sceneReflection, reflectFade);
    reflection = lerp(reflection, lit, 0.6f);

    // Refraction only bends toward scene that lies behind the surface.
    float refractStrength = saturate((1.2f - fresnel2) * depthRatio * 100.0f);
    float2 refractOffset = normal.xy * 0.1f * refractStrength;
    float behind = hasDepth > 0.5f ? (SceneViewDepth(screenUv + refractOffset) > viewDepth ? 1.0f : 0.0f) : 1.0f;
    float3 refracted = tex2Dlod(s_sceneColor, float4(screenUv + refractOffset * behind, 0.0f, 0.0f)).rgb;
    float absorb = (1.0f - fresnel2 * 0.1f) * water.a;
    refracted = hasColor > 0.5f ? refracted : lit;
    float reflectBlend = 0.1f + fresnel2 * 0.5f;
    float3 color = lerp(lerp(refracted, lit, absorb), reflection, reflectBlend);

    float3 halfVector = normalize(c_toSun.xyz - view);
    float specular = pow(saturate(dot(halfVector, normal)), c_toSun.w) + max(normal.z - 0.8f, 0.0f);

    // Soft shoreline over the scene thickness, foam where the water is thin.
    float edgeScale = 0.2f + fresnel2 * 0.5f;
    float shore = smoothstep(0.0f, 1.2f * edgeScale, thick);
    float foamFade = 1.0f - smoothstep(0.0f, 2.5f * edgeScale, (1.0f - view.z) * thick);
    float3 foam = tex2D(s_foam, IN.foamUv.xy - normal.xy).rgb + tex2D(s_foam, normal.yx * 0.2f + IN.foamUv.zw).rgb;
    color += (1.1f - min(dist * 0.006667f, 1.0f)) * foamFade * c_flags.x * normal.z * foam;

    color += saturate(dot(c_toSun.xyz, normal)) * c_surface.z * c_diffuse.rgb * lit;
    color += c_surface.w * specular * c_specular.rgb * fresnel2;

    float fog = saturate(dist * c_fog.x + c_fog.y);
    color = lerp(c_fogColor.rgb, color, fog);

    float alpha = saturate(saturate(-thick) * (1.0f - shore) + shore);
    alpha *= hasColor > 0.5f ? 1.0f : lerp(absorb, 1.0f, reflectBlend);
    return float4(color, alpha);
}
