// HoT: copies the INTZ scene depth into an R32F target for the retail liquid shaders, drawn with pre-transformed vertices.

sampler2D s_depth : register(s0);

float4 main(float2 uv : TEXCOORD0) : COLOR {
    return tex2D(s_depth, uv).rrrr;
}
