// Retail magma liquid (LiquidMaterial 2), vertex half. Liquid::CMaterialMagmaRetail::Render fills the constants.
// c_uvTransform holds six 2x3 transforms as row pairs: the sine noise offset, the two noise volume lookups and the three layers.

float4 c_modelViewProj[4] : register(c0);
float4 c_worldFromCamera[4] : register(c4);
float4 c_uvTransform[12] : register(c8);

struct VsIn {
    float3 position : POSITION;
    float4 color : COLOR0;
    float2 uv : TEXCOORD0;
    float2 depth : TEXCOORD1;
};

struct VsOut {
    float4 position : POSITION;
    float4 sineNoiseA : TEXCOORD0;
    float4 noiseBLayer0 : TEXCOORD1;
    float4 layer12 : TEXCOORD2;
    float4 eye : TEXCOORD3;
    float viewDepth : TEXCOORD4;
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
    // w is the height above the terrain, the chunk mesh matches the terrain triangles so it interpolates exactly.
    OUT.eye = float4(Transform(c_worldFromCamera, IN.position).xyz, IN.depth.y);
    OUT.viewDepth = OUT.position.w;
    OUT.sineNoiseA = float4(UvTransform(0, IN.uv), UvTransform(1, IN.uv));
    OUT.noiseBLayer0 = float4(UvTransform(2, IN.uv), UvTransform(3, IN.uv));
    OUT.layer12 = float4(UvTransform(4, IN.uv), UvTransform(5, IN.uv));
    return OUT;
}
