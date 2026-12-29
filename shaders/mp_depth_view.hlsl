#ifndef DEPTH_SAMPLES
#define DEPTH_SAMPLES 1
#endif

#if DEPTH_SAMPLES > 1
Texture2DMS<float> DepthBuffer : register(t0);
#else
Texture2D<float> DepthBuffer : register(t0);
#endif

cbuffer DepthView : register(b0)
{
    float2 depthSize;
    float2 padding;
};

struct Vertex
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

float4 main(Vertex vertex) : SV_Target
{
    int2 pixel = int2(vertex.uv * depthSize);

#if DEPTH_SAMPLES > 1
    float depth = DepthBuffer.Load(pixel, 0);
#else
    float depth = DepthBuffer.Load(int3(pixel, 0));
#endif

    float nearness = saturate(1.0 - depth);
    float shade = pow(nearness, 0.2);

    if (depth >= 1.0)
    {
        return float4(0.05, 0.0, 0.15, 1.0);
    }
    return float4(shade, shade, shade, 1.0);
}
