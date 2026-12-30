#include "mp_ray_frame.hlsli"

Texture2D<float4> Rays : register(t0);
Texture2D<float2> OpenPastTheCharacter : register(t1);
SamplerState ClampSampler : register(s0);

static const int kArcSamplesPerSide = 12;
static const float kArcStepRadians = 0.044;
static const float kLeastOpenSky = 1.0 / 255.0;
static const float kLeastSeen = 4.0 / 255.0;
static const float kNothingSeen = 2.0;

float OpenSkyAt(float2 texel)
{
    float2 open = OpenPastTheCharacter.SampleLevel(ClampSampler, texel * RayTexelSize(), 0.0);
    return open.x > kLeastSeen ? open.y / open.x : kNothingSeen;
}

float LeastOpenSkyOnOneSide(float2 fromSun, float turn)
{
    float least = kNothingSeen;
    [unroll] for (int index = 1; index <= kArcSamplesPerSide; ++index)
    {
        float sine;
        float cosine;
        sincos(index * turn, sine, cosine);
        float2 turned = float2(fromSun.x * cosine - fromSun.y * sine, fromSun.x * sine + fromSun.y * cosine);
        least = min(least, OpenSkyAt(SunUv() * RayTargetSize() + turned));
    }
    return least < kNothingSeen ? least : 0.0;
}

float4 main(float4 position : SV_Position) : SV_Target
{
    float2 fromSun = position.xy - SunUv() * RayTargetSize();
    float2 uv = position.xy * RayTexelSize();
    float seen = OpenPastTheCharacter.SampleLevel(ClampSampler, uv, 0.0).x;
    float4 rays = seen > kLeastSeen ? Rays.SampleLevel(ClampSampler, uv, 0.0) / seen : 0.0;
    float shadow = max(LeastOpenSkyOnOneSide(fromSun, kArcStepRadians),
                       LeastOpenSkyOnOneSide(fromSun, -kArcStepRadians));
    float share = saturate((rays.a - shadow) / max(rays.a, kLeastOpenSky));
    return float4(rays.rgb * share, 1.0);
}
