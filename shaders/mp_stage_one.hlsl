cbuffer StageOne : register(b0)
{
    float4 tint;
};

struct Vertex
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

float4 main(Vertex vertex) : SV_Target
{
    float2 centred = vertex.uv * 2.0 - 1.0;
    float edge = saturate(dot(centred, centred) * 0.75);
    return float4(tint.rgb, tint.a * edge);
}
