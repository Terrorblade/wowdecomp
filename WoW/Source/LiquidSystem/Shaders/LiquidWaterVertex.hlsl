// Retail water and ocean vertex half (LiquidMaterial 1, procwater above, high quality), constants from Liquid::CMaterialWaterRetail::Render.

float4 c_modelViewProj[4] : register(c0);
float4 c_worldFromCamera[4] : register(c4);
float4 c_cameraPos : register(c8);
float4 c_rotationA : register(c9);
float4 c_rotationB : register(c10);
float4 c_flow : register(c11);
float4 c_depthCurve : register(c12);
float4 c_colorParams : register(c13);

struct VsIn {
    float3 position : POSITION;
    float4 color : COLOR0;
    float2 uv : TEXCOORD0;
    float2 depth : TEXCOORD1;
};

struct VsOut {
    float4 position : POSITION;
    float4 uvCoarse : TEXCOORD0;
    float4 uvFine : TEXCOORD1;
    float4 foamUv : TEXCOORD2;
    float4 worldRel : TEXCOORD3;
    float2 gapDepth : TEXCOORD4;
    float4 color : COLOR0;
};

float4 Transform(float4 rows[4], float3 p) {
    return p.x * rows[0] + p.y * rows[1] + p.z * rows[2] + rows[3];
}

float2 Rotate(float4 rotation, float2 p) {
    return p.x * rotation.xy + p.y * rotation.zw;
}

// Retail's flow matrix only translates, and its output comes back with the axes swapped.
float2 Flow(float2 p) {
    return (p + c_flow.xy).yx;
}

VsOut main(VsIn IN) {
    VsOut OUT;
    OUT.position = Transform(c_modelViewProj, IN.position);

    float3 worldRel = Transform(c_worldFromCamera, IN.position).xyz;
    float3 world = worldRel + c_cameraPos.xyz;

    // Retail maps water by world position at 0.06 per yard, for terrain and WMO liquid alike.
    float2 uv = world.xy * 0.06f;
    float2 setA = Rotate(c_rotationA, uv * 0.03125f);
    float2 setB = Rotate(c_rotationB, (uv + 0.5f) * -0.03125f);
    float2 foamBase = setA * 228.0f;

    OUT.uvCoarse = float4(Flow(setA), Flow(setB));
    OUT.uvFine = float4(Flow(setA * c_flow.w), Flow(setB * c_flow.w));

    float2 wobble = float2(sin(c_flow.z * 4.0f + world.x), cos(c_flow.z * 2.0f + world.y));
    OUT.foamUv = float4(wobble * 0.1f, wobble * 0.05f + foamBase + 0.5f);

    // Retail lerps the close and far colors by its depth curve of the MH2O depth byte.
    float d = IN.depth.x;
    float curve = min(c_depthCurve.x + c_depthCurve.y * d + c_depthCurve.z * d * d + c_depthCurve.w * d * d * d, 1.0f);
    OUT.worldRel = float4(worldRel, curve * c_colorParams.x);
    OUT.gapDepth = float2(IN.depth.y, OUT.position.w);
    OUT.color = IN.color;

    return OUT;
}
