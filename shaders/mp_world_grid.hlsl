Texture2D<float> DepthBuffer : register(t0);

cbuffer WorldGrid : register(b0)
{
    float4 cameraRight;
    float4 cameraUp;
    float4 cameraForward;
    float4 cameraPosition;
    float4 projection;
    float4 lightDirection;
    float4 nearFogColour;
    float4 farFogColour;
    float4 screen;
};

struct Vertex
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

static const float kGridYards = 10.0;
static const float kFadeStart = 80.0;
static const float kFadeEnd = 200.0;
static const float kRingInner = 0.030;
static const float kRingOuter = 0.036;

bool Inside(float2 pixel, float2 corner, float size)
{
    return all(pixel >= corner) && all(pixel < corner + size);
}

float4 main(Vertex vertex) : SV_Target
{
    float2 pixel = vertex.uv * screen.xy;
    if (Inside(pixel, float2(40.0, 200.0), 60.0))
    {
        return float4(nearFogColour.rgb, 1.0);
    }
    if (Inside(pixel, float2(110.0, 200.0), 60.0))
    {
        return float4(farFogColour.rgb, 1.0);
    }

    float2 clip = float2(vertex.uv.x * 2.0 - 1.0, 1.0 - vertex.uv.y * 2.0);
    float3 ray = cameraRight.xyz * (clip.x / projection.x) + cameraUp.xyz * (clip.y / projection.y) +
                 cameraForward.xyz;

    float separation = acos(clamp(dot(normalize(ray), lightDirection.xyz), -1.0, 1.0));
    if (separation > kRingInner && separation < kRingOuter)
    {
        return float4(1.0, 0.9, 0.1, 1.0);
    }

    float depth = DepthBuffer.Load(int3(int2(pixel), 0));
    float worldDepth = (depth - screen.z) / (screen.w - screen.z);
    float distance = projection.w / min(worldDepth - projection.z, -1.0e-7);
    if (worldDepth > 1.0 || distance > kFadeEnd)
    {
        return float4(0.0, 0.0, 0.0, 0.0);
    }

    float3 world = cameraPosition.xyz + ray * distance;
    float2 cell = abs(frac(world.xy / kGridYards - 0.5) - 0.5) * kGridYards;
    float width = 0.05 + distance * 2.5 / (projection.y * screen.y);
    float2 lines = 1.0 - smoothstep(width, width * 1.8, cell);
    float strength = max(lines.x, lines.y) * (1.0 - smoothstep(kFadeStart, kFadeEnd, distance));
    float3 colour = lines.x > lines.y ? float3(1.0, 0.15, 0.1) : float3(0.1, 1.0, 0.25);
    return float4(colour, strength * 0.85);
}
