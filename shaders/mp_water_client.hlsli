#ifndef MP_WATER_CLIENT_HLSLI
#define MP_WATER_CLIENT_HLSLI

cbuffer ClientConstants : register(b0)
{
    float4 client[32];
};

Texture2D SceneBelow : register(t0);
Texture2D GroundDepth : register(t6);
SamplerState SceneSampler : register(s0);
SamplerState GroundSampler : register(s6);

struct WaterVertex
{
    float4 position : SV_Position;
    float4 ripples : TEXCOORD0;
    float4 swell : TEXCOORD1;
    float4 foam : TEXCOORD2;
    float2 depthColour : TEXCOORD3;
#ifdef RIPPLED
    float clientFog : FOG0;
#endif
    float3 fromCamera : TEXCOORD4;
    float3 normal : TEXCOORD5;
    float4 clip : TEXCOORD6;
};

float ViewDepth(float3 fromCamera)
{
    return dot(fromCamera, float3(client[5].z, client[6].z, client[7].z)) + client[8].z;
}

float2 ScreenPlace(float4 clip)
{
    return clip.xy / clip.w * client[26].xy + client[26].zw;
}

float WaterYards(WaterVertex vertex)
{
    float surface = ViewDepth(vertex.fromCamera);
    float ground = GroundDepth.Sample(GroundSampler, ScreenPlace(vertex.clip)).x;
    return max(ground - surface, 0.0) * length(vertex.fromCamera) / max(surface, 0.01);
}

#endif
