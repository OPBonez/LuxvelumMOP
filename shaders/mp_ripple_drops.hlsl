cbuffer RainDrops : register(b11)
{
    float strength;
    float3 unused;
};

Texture2D Disc : register(t0);
SamplerState DiscSampler : register(s0);

struct DiscVertex
{
    float4 clip : SV_Position;
    float3 disc : TEXCOORD0;
};

float4 main(DiscVertex vertex) : SV_Target
{
    return float4(Disc.Sample(DiscSampler, vertex.disc.xy).x * vertex.disc.z * strength, 0.0, 0.0, 1.0);
}
