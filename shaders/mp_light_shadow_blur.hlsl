#include "mp_light_shadow_frame.hlsli"

Texture2D<float4> Nearer : register(t0);
Texture2D<float4> Farther : register(t1);
SamplerState ClampSampler : register(s0);

static const float kFirstOffset = FIRST_OFFSET;

SlicedShadow main(float4 position : SV_Position)
{
    float2 size;
    Nearer.GetDimensions(size.x, size.y);
    SlicedShadow blurred;
    blurred.nearer = 0.0;
    blurred.farther = 0.0;
    [unroll] for (int tap = 0; tap < 4; ++tap)
    {
        float2 uv = (position.xy + kFirstOffset + 2.0 * float2(tap & 1, tap >> 1)) / size;
        blurred.nearer += Nearer.SampleLevel(ClampSampler, uv, 0.0) * 0.25;
        blurred.farther += Farther.SampleLevel(ClampSampler, uv, 0.0) * 0.25;
    }
    return blurred;
}
