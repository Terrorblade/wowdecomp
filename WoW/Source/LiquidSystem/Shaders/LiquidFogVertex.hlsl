// Retail liquid fog (LiquidMaterial 10), vertex half. Liquid::CMaterialFogRetail::Render fills the constants.
// c_uvTransform holds two 2x3 transforms as row pairs, rotation, scale and flow for each density lookup.

float4 c_modelViewProj[4] : register(c0);
float4 c_worldFromCamera[4] : register(c4);
float4 c_uvTransform[4] : register(c8);

struct VsIn {
    float3 position : POSITION;
    float4 color : COLOR0;
    float2 uv : TEXCOORD0;
    float2 depth : TEXCOORD1;
};

struct VsOut {
    float4 position : POSITION;
    float4 density : TEXCOORD0;
    float4 eye : TEXCOORD1;
};

float4 Transform(float4 rows[4], float3 p) {
    return p.x * rows[0] + p.y * rows[1] + p.z * rows[2] + rows[3];
}

float2 UvTransform(int index, float2 uv) {
    float4 u = c_uvTransform[index * 2];
    float4 v = c_uvTransform[index * 2 + 1];
    return float2(dot(u.xyz, float3(uv, 1.0f)), dot(v.xyz, float3(uv, 1.0f)));
}

VsOut main(VsIn IN) {
    VsOut OUT;
    OUT.position = Transform(c_modelViewProj, IN.position);
    OUT.eye = float4(Transform(c_worldFromCamera, IN.position).xyz, OUT.position.w);
    // Retail offsets the second lookup by half a repeat so the two layers do not line up.
    OUT.density = float4(UvTransform(0, IN.uv), UvTransform(1, IN.uv + 0.5f));
    return OUT;
}
