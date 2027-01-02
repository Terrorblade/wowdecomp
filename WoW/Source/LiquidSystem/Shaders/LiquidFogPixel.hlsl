// Retail liquid fog pixel half (LiquidMaterial 10), retail's exponential volume over the scene depth behind the surface,
// or without the depth copy the thin tinted layer of the variant that has no depth target.

sampler2D s_density : register(s0);
sampler2D s_sceneDepth : register(s1);

float4 c_color : register(c0);
float4 c_params : register(c1);
float4 c_fogColor : register(c2);
float4 c_fog : register(c3);
float4 c_scene : register(c4);
float4 c_volume : register(c5);

struct PsIn {
    float4 density : TEXCOORD0;
    float4 eye : TEXCOORD1;
    float2 vpos : VPOS;
};

float4 main(PsIn IN) : COLOR {
    float4 a = tex2D(s_density, IN.density.xy).argb;
    float4 b = tex2D(s_density, IN.density.zw).argb;
    float4 density = a * b + b;

    float3 color = density.yzw * c_color.rgb;
    float alpha = (saturate(density.x) * c_params.x + 0.3f) * 0.5f;

    // Retail's path runs the scene depth behind the surface, capped looking up out of the volume, thinned by the camera height.
    float stored = tex2Dlod(s_sceneDepth, float4((IN.vpos + 0.5f) * c_scene.xy, 0.0f, 0.0f)).r;
    float thick = c_scene.w / (stored - c_scene.z) - IN.eye.w;
    float path = abs(thick) * c_volume.y;
    float rayUp = thick * IN.eye.z / length(IN.eye.xyz);
    path = rayUp > 0.01f ? min(saturate(density.x) * 2.0f, path) : path;
    float volumeAlpha = 1.0f - min(exp(-path * saturate(density.x) * c_volume.z), 1.0f);
    color = c_volume.x > 0.5f ? c_color.rgb * c_color.a : color;
    alpha = c_volume.x > 0.5f ? volumeAlpha : alpha;

    float fog = saturate(length(IN.eye.xyz) * c_fog.x + c_fog.y);
    color = lerp(c_fogColor.rgb, color, fog);

    return float4(color, alpha);
}
