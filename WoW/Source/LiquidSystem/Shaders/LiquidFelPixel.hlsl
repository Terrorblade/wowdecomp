// Retail fel liquid (LiquidMaterial 13), pixel half. The normal frames are BC5 transcoded to DXT5, x in alpha and y in green.

sampler2D s_deep : register(s0);
sampler2D s_shallow : register(s1);
sampler2D s_specular : register(s2);
sampler2D s_shore : register(s3);
sampler2D s_emissive : register(s4);
sampler2D s_normalA : register(s5);
sampler2D s_normalB : register(s6);

float4 c_toSun : register(c0);
float4 c_ambient : register(c1);
float4 c_diffuse : register(c2);
float4 c_specular : register(c3);
float4 c_fogColor : register(c4);
float4 c_params0 : register(c5);
float4 c_params1 : register(c6);
float4 c_depthCurve : register(c7);
float4 c_shore : register(c8);

struct PsIn {
    float4 uv01 : TEXCOORD0;
    float4 uv23 : TEXCOORD1;
    float4 uv4Raw : TEXCOORD2;
    float4 eyeDepth : TEXCOORD3;
    float fog : TEXCOORD4;
    float shore : TEXCOORD5;
};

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

    float d = IN.eyeDepth.w;
    float depth = saturate(c_depthCurve.x + c_depthCurve.y * d + c_depthCurve.z * d * d + c_depthCurve.w * d * d * d);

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

    // Retail fades into the shore strip over 1 / Float[11] yards of scene depth, the height above the terrain stretched along the view ray stands in for it.
    float rayYards = IN.shore / max(abs(normalize(IN.eyeDepth.xyz).z), 0.05f);
    float shoreFade = saturate(c_shore.x * rayYards);
    float4 shore = tex2D(s_shore, float2(IN.uv01.z, 1.0f - shoreFade));
    color = lerp(shore.rgb, color, shoreFade * shore.a);

    color = lerp(c_fogColor.rgb, color, IN.fog);

    // Retail computes an alpha from the strip but writes 1, the tar is opaque and the waterline is where it meets the terrain.
    return float4(color, 1.0f);
}
