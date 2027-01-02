// Retail ley line and void water vertex half (LiquidMaterial 12, procleyline above, high quality), constants from Liquid::CMaterialLeyLineRetail::Render.

float4 c_modelViewProj[4] : register(c0);
float4 c_worldFromCamera[4] : register(c4);
float4 c_cameraPos : register(c8);
float4 c_detailFlow0 : register(c9);
float4 c_detailFlow1 : register(c10);
float4 c_bumpFlow : register(c11);
float4 c_depthCurve : register(c12);
float4 c_params : register(c13);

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
    float4 uvDetail : TEXCOORD2;
    float4 worldRel : TEXCOORD3;
    float2 gapDepth : TEXCOORD4;
};

float4 Transform(float4 rows[4], float3 p) {
    return p.x * rows[0] + p.y * rows[1] + p.z * rows[2] + rows[3];
}

// Retail's scaled flow matrix, x is the scale and yz the scroll.
float2 Flow(float4 flow, float2 p) {
    return p * flow.x + flow.yz;
}

VsOut main(VsIn IN) {
    VsOut OUT;
    OUT.position = Transform(c_modelViewProj, IN.position);

    float3 worldRel = Transform(c_worldFromCamera, IN.position).xyz;
    float2 uv = (worldRel.xy + c_cameraPos.xy) * 0.06f;

    float2 setA = uv * 0.03125f;
    float2 setB = (uv + 0.5f) * -0.03125f;
    float fine = c_bumpFlow.w;
    OUT.uvCoarse = float4(Flow(c_bumpFlow, setA).yx, Flow(c_bumpFlow, setB).yx);
    OUT.uvFine = float4(Flow(c_bumpFlow, setA * fine).yx, Flow(c_bumpFlow, setB * fine).yx);
    OUT.uvDetail = float4(Flow(c_detailFlow0, uv), Flow(c_detailFlow1, uv));

    // Retail's alpha is nearly one, lowered by a tiny share of the depth curve.
    float d = IN.depth.x;
    float curve = min(c_depthCurve.x + c_depthCurve.y * d + c_depthCurve.z * d * d + c_depthCurve.w * d * d * d, 1.0f);
    OUT.worldRel = float4(worldRel, 1.0f - (1.0f - curve) * c_params.x);
    OUT.gapDepth = float2(IN.depth.y, OUT.position.w);

    return OUT;
}
