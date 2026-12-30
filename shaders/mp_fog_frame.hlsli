Texture2D<float> DepthBuffer : register(t0);

static const int kMostLayers = 3;
static const int kRegistersPerLayer = 4;

cbuffer WorldFog : register(b0)
{
    float4 cameraRight;
    float4 cameraUp;
    float4 cameraForward;
    float4 cameraPosition;
    float4 projection;
    float4 lightDirection;
    float4 fogColour;
    float4 screen;
    float4 layers;
    float4 ground;
    float4 march;
    float4 zoneLayers[kMostLayers * kRegistersPerLayer];
};

struct Vertex
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

float Dither(float2 pixel)
{
    return frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715)))) - 0.5;
}

float3 RayAtUnitDepth(float2 uv)
{
    float2 clip = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    return cameraRight.xyz * (clip.x / projection.x) + cameraUp.xyz * (clip.y / projection.y) + cameraForward.xyz;
}

float ForwardDistance(float depth)
{
    float worldDepth = saturate((depth - screen.z) / (screen.w - screen.z));
    return min(projection.w / min(worldDepth - projection.z, -1.0e-7), ground.y);
}
