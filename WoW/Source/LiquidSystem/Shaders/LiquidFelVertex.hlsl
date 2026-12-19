// Retail fel liquid (LiquidMaterial 13), vertex half. Liquid::CMaterialFel::Render fills the constants.

float4 c_modelViewProj[4] : register(c0);
float4 c_worldFromCamera[4] : register(c4);
float4 c_fog : register(c8);
float4 c_uvTransform[5] : register(c9);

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
    float fog : TEXCOORD4;
    float shore : TEXCOORD5;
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
    OUT.eyeDepth = float4(eye, IN.depth.x);
    OUT.shore = IN.depth.y;

    OUT.uv01 = float4(UvTransform(c_uvTransform[0], IN.uv), UvTransform(c_uvTransform[1], IN.uv));
    OUT.uv23 = float4(UvTransform(c_uvTransform[2], IN.uv), UvTransform(c_uvTransform[3], IN.uv));
    OUT.uv4Raw = float4(UvTransform(c_uvTransform[4], IN.uv), IN.uv);

    // The classic liquid fog line, saturate(distance * x + y).
    OUT.fog = saturate(length(eye) * c_fog.x + c_fog.y);

    return OUT;
}
