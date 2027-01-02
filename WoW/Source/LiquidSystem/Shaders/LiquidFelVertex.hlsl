// Retail fel liquid (LiquidMaterial 13), vertex half. Liquid::CMaterialFel::Render fills the constants.

float4 c_modelViewProj[4] : register(c0);
float4 c_worldFromCamera[4] : register(c4);
float4 c_uvTransform[5] : register(c8);
float4 c_depthCurve : register(c13);

struct VsIn {
    float3 position : POSITION;
    float4 color : COLOR0;
    float2 uv : TEXCOORD0;
    float2 depth : TEXCOORD1;
};

struct VsOut {
    float4 position : POSITION;
    float4 uv01 : TEXCOORD0;
    float4 uv23 : TEXCOORD1;
    float4 uv4Raw : TEXCOORD2;
    float4 eyeDepth : TEXCOORD3;
    float2 gapDepth : TEXCOORD4;
};

float4 Transform(float4 rows[4], float3 p) {
    return p.x * rows[0] + p.y * rows[1] + p.z * rows[2] + rows[3];
}

float2 UvTransform(float4 t, float2 uv) {
    return uv * t.x + t.yz;
}

VsOut main(VsIn IN) {
    VsOut OUT;
    OUT.position = Transform(c_modelViewProj, IN.position);

    float3 eye = Transform(c_worldFromCamera, IN.position).xyz;
    // Retail shades by its depth curve of the MH2O depth byte, taken per vertex and capped at 1.
    float d = IN.depth.x;
    float shade = min(c_depthCurve.x + c_depthCurve.y * d + c_depthCurve.z * d * d + c_depthCurve.w * d * d * d, 1.0f);
    OUT.eyeDepth = float4(eye, shade);
    // Height above the terrain, the chunk mesh matches the terrain triangles so it interpolates exactly, then the view depth.
    OUT.gapDepth = float2(IN.depth.y, OUT.position.w);

    OUT.uv01 = float4(UvTransform(c_uvTransform[0], IN.uv), UvTransform(c_uvTransform[1], IN.uv));
    OUT.uv23 = float4(UvTransform(c_uvTransform[2], IN.uv), UvTransform(c_uvTransform[3], IN.uv));
    OUT.uv4Raw = float4(UvTransform(c_uvTransform[4], IN.uv), IN.uv);

    return OUT;
}
