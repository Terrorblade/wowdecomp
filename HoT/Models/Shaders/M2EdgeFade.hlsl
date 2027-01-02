// Diffuse_EdgeFade_* twins of the stock M2 vertex shaders, the stock math plus the modern silhouette fade on the vertex color.
// TEXMODE 0 = T1, 1 = T1_T2, 2 = Env. LIGHTING, LOCAL_LIGHTS, BONES and SHADOW follow the stock permutation index.

#ifndef TEXMODE
#define TEXMODE 0
#endif

#ifndef LIGHTING
#define LIGHTING 0
#endif

#ifndef LOCAL_LIGHTS
#define LOCAL_LIGHTS 0
#endif

#ifndef BONES
#define BONES 0
#endif

#ifndef SHADOW
#define SHADOW 0
#endif

#if TEXMODE == 1
#define SEM_POS TEXCOORD2
#define SEM_NORMAL TEXCOORD3
#define SEM_SHADOW0 TEXCOORD4
#define SEM_SHADOW1 TEXCOORD5
#define SEM_SHADOW2 TEXCOORD6
#else
#define SEM_POS TEXCOORD1
#define SEM_NORMAL TEXCOORD2
#define SEM_SHADOW0 TEXCOORD3
#define SEM_SHADOW1 TEXCOORD4
#define SEM_SHADOW2 TEXCOORD5
#endif

float4 c_projection[4] : register(c2);
float4 c_tex0[2] : register(c6);
float4 c_tex1[2] : register(c8);
float4 c_sunColor : register(c10);
float4 c_ambient : register(c11);
float4 c_sunDir : register(c12);
float4 c_lightColor[4] : register(c17);
float4 c_lightPos[4] : register(c21);
float4 c_lightAtten[3] : register(c25);
float4 c_diffuse : register(c28);
float4 c_emissive : register(c29);
float4 c_fog : register(c30);
float4 c_bones[192] : register(c31);
float4 c_shadow[12] : register(c224);
float4 c_edgeFade : register(c240);

struct VsInput {
    float4 position : POSITION;
#if BONES == 2
    float4 weights : BLENDWEIGHT;
#endif
#if BONES > 0
    float4 indices : BLENDINDICES;
#endif
    float3 normal : NORMAL;
#if TEXMODE != 2
    float2 tex0 : TEXCOORD0;
#endif
#if TEXMODE == 1
    float2 tex1 : TEXCOORD1;
#endif
};

struct VsOutput {
    float4 position : POSITION;
    float4 color : COLOR0;
    float2 tex0 : TEXCOORD0;
#if TEXMODE == 1
    float2 tex1 : TEXCOORD1;
#endif
#if SHADOW > 0
    float3 viewPos : SEM_POS;
    float3 viewNormal : SEM_NORMAL;
#endif
#if SHADOW == 1
    float3 shadow0 : SEM_SHADOW0;
#elif SHADOW == 2
    float4 shadow0 : SEM_SHADOW0;
    float4 shadow1 : SEM_SHADOW1;
    float4 shadow2 : SEM_SHADOW2;
#endif
    float fog : FOG;
};

float2 TransformCoord(float2 uv, float4 row0, float4 row1) {
    float3 coord = float3(uv, 1.0);
    return float2(dot(row0.xyw, coord), dot(row1.xyw, coord));
}

VsOutput main(VsInput input) {
    VsOutput output;

#if BONES == 2
    int4 index = (int4)(input.indices * 3.0);
    float4 row0 = c_bones[index.x] * input.weights.x + c_bones[index.y] * input.weights.y + c_bones[index.z] * input.weights.z + c_bones[index.w] * input.weights.w;
    float4 row1 = c_bones[index.x + 1] * input.weights.x + c_bones[index.y + 1] * input.weights.y + c_bones[index.z + 1] * input.weights.z + c_bones[index.w + 1] * input.weights.w;
    float4 row2 = c_bones[index.x + 2] * input.weights.x + c_bones[index.y + 2] * input.weights.y + c_bones[index.z + 2] * input.weights.z + c_bones[index.w + 2] * input.weights.w;
#elif BONES == 1
    int index = (int)(input.indices.x * 3.0);
    float4 row0 = c_bones[index];
    float4 row1 = c_bones[index + 1];
    float4 row2 = c_bones[index + 2];
#else
    float4 row0 = c_bones[0];
    float4 row1 = c_bones[1];
    float4 row2 = c_bones[2];
#endif

    float4 viewPos = float4(dot(row0, input.position), dot(row1, input.position), dot(row2, input.position), 1.0);
    float3 normal = normalize(float3(dot(row0.xyz, input.normal), dot(row1.xyz, input.normal), dot(row2.xyz, input.normal)));

    output.position = float4(dot(c_projection[0], viewPos), dot(c_projection[1], viewPos), dot(c_projection[2], viewPos), dot(c_projection[3], viewPos));
    output.fog = min(pow(max(viewPos.z * c_fog.x + c_fog.y, 0.0), c_fog.z), 1.0);

#if LIGHTING
    float3 light = c_ambient.xyz + saturate(dot(-c_sunDir.xyz, normal)) * c_sunColor.xyz;

    [unroll]
    for (int i = 0; i < LOCAL_LIGHTS; i++) {
        float3 toLight = c_lightPos[i].xyz - viewPos.xyz;
        float distSq = dot(toLight, toLight);
        float invDist = rsqrt(distSq);
        float dist = distSq * invDist;
        float facing = max(dot(toLight, normal) * invDist, 0.0);
        float atten = 1.0 / (c_lightAtten[0][i] + c_lightAtten[1][i] * dist + c_lightAtten[2][i] * distSq);
        light += c_lightColor[i].xyz * (atten * facing);
    }

    float4 color = saturate(c_diffuse * float4(saturate(light), 1.0) + c_emissive);
#else
    float4 color = saturate(c_diffuse + c_emissive);
#endif

    float3 eye = normalize(viewPos.xyz);
    float facingEye = min(abs(dot(-eye, normal)), 1.0);
    float fade = pow(saturate((facingEye - c_edgeFade.x) * c_edgeFade.y), c_edgeFade.z);
    output.color = color * float4(lerp(1.0, fade, c_edgeFade.w).xxx, fade);

#if TEXMODE == 2
    float3 reflected = 2.0 * dot(eye, normal) * normal - eye;
    float3 sphere = float3(reflected.xy, reflected.z + 1.0);
    output.tex0 = reflected.xy * rsqrt(dot(sphere, sphere)) * 0.5 + 0.5;
#else
    output.tex0 = TransformCoord(input.tex0, c_tex0[0], c_tex0[1]);
#endif

#if TEXMODE == 1
    output.tex1 = TransformCoord(input.tex1, c_tex1[0], c_tex1[1]);
#endif

#if SHADOW > 0
    output.viewPos = viewPos.xyz;
    output.viewNormal = normal;
#endif

#if SHADOW == 1
    output.shadow0 = float3(dot(viewPos, c_shadow[0]), dot(viewPos, c_shadow[1]), dot(viewPos, c_shadow[2]));
#elif SHADOW == 2
    output.shadow0 = float4(dot(viewPos, c_shadow[0]), dot(viewPos, c_shadow[1]), dot(viewPos, c_shadow[2]), dot(viewPos, c_shadow[9]));
    output.shadow1 = float4(dot(viewPos, c_shadow[3]), dot(viewPos, c_shadow[4]), dot(viewPos, c_shadow[5]), dot(viewPos, c_shadow[10]));
    output.shadow2 = float4(dot(viewPos, c_shadow[6]), dot(viewPos, c_shadow[7]), dot(viewPos, c_shadow[8]), dot(viewPos, c_shadow[11]));
#endif

    return output;
}
