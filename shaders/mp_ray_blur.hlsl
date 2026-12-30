#include "mp_ray_frame.hlsli"

Texture2D<float4> Rays : register(t0);
Texture2D<float2> OpenPastTheCharacter : register(t1);
SamplerState ClampSampler : register(s0);

static const int kTaps = 8;
static const float kDecayPerTap = 0.9;

struct BlurredRays
{
    float4 rays : SV_Target0;
    float2 open : SV_Target1;
};

BlurredRays main(float4 position : SV_Position)
{
    float2 uv = position.xy * RayTexelSize();
    float2 tapStep = (SunUv() - uv) * raySun.z;
    float weight = 1.0;
    float total = 0.0;
    BlurredRays blurred;
    blurred.rays = 0.0;
    blurred.open = 0.0;
    [unroll] for (int tap = 0; tap < kTaps; ++tap)
    {
        float2 tapUv = uv + tapStep * tap;
        blurred.rays += Rays.SampleLevel(ClampSampler, tapUv, 0.0) * weight;
        blurred.open += OpenPastTheCharacter.SampleLevel(ClampSampler, tapUv, 0.0) * weight;
        total += weight;
        weight *= kDecayPerTap;
    }
    blurred.rays /= total;
    blurred.open /= total;
    return blurred;
}
