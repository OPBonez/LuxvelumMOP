#include "mp_fog_frame.hlsli"
#include "mp_ray_frame.hlsli"
#include "mp_ray_character.hlsli"

Texture2D<float4> SceneBeforeFog : register(t1);
SamplerState ClampSampler : register(s0);

static const float3 kLumaWeights = float3(0.299, 0.587, 0.114);
static const float kLeastLuminance = 0.12;
static const float kRampSlope = 4.0;
static const float kSunFalloff = 8.0;
static const int kSourceTexels = 2;
static const int kDepthTaps = 2;

struct RayMask
{
    float4 rays : SV_Target0;
    float2 open : SV_Target1;
};

float2 SkyShare(float2 firstPixel, float2 pixelsPerTap)
{
    float2 share = 0.0;
    [unroll] for (int y = 0; y < kDepthTaps; ++y)
    {
        [unroll] for (int x = 0; x < kDepthTaps; ++x)
        {
            float2 pixel = min(firstPixel + float2(x, y) * pixelsPerTap, screen.xy - 0.5);
            float depth = DepthBuffer.Load(int3(int2(pixel), 0));
            bool sky = IsSky(depth);
            share += float2(sky ? 1.0 : 0.0, sky || OnTheOwnCharacter(pixel, depth) ? 1.0 : 0.0);
        }
    }
    return share / (kDepthTaps * kDepthTaps);
}

float3 BrightSky(float3 scene, float skyShare, float seen)
{
    if (seen <= 0.0)
    {
        return 0.0;
    }
    float3 sky = scene / seen;
    return sky * skyShare * saturate((dot(sky, kLumaWeights) - kLeastLuminance) * kRampSlope);
}

RayMask main(float4 position : SV_Position)
{
    float2 rayTexel = floor(position.xy);
    float2 pixelsPerRayTexel = screen.xy * RayTexelSize();
    float2 pixelsPerTap = pixelsPerRayTexel / (kSourceTexels * kDepthTaps);
    float2 origin = rayTexel * pixelsPerRayTexel;
    float3 direction = normalize(RayAtUnitDepth(position.xy * RayTexelSize()));
    float falloff = pow(saturate(dot(direction, lightDirection.xyz)), kSunFalloff);
    float3 bright = 0.0;
    float open = 0.0;
    float seenPast = 0.0;
    [unroll] for (int y = 0; y < kSourceTexels; ++y)
    {
        [unroll] for (int x = 0; x < kSourceTexels; ++x)
        {
            float2 source = float2(x, y);
            float2 uv = (rayTexel + (source + 0.5) / kSourceTexels) * RayTexelSize();
            float3 scene = SceneBeforeFog.SampleLevel(ClampSampler, uv, 0.0).rgb;
            float2 share = SkyShare(origin + (source * kDepthTaps + 0.5) * pixelsPerTap, pixelsPerTap);
            float seen = 1.0 - (share.y - share.x);
            bright += BrightSky(scene, share.x, seen);
            open += share.x;
            seenPast += seen;
        }
    }
    float samples = kSourceTexels * kSourceTexels;
    RayMask mask;
    mask.rays = float4(bright * falloff, open) / samples;
    mask.open = float2(seenPast, open) / samples;
    return mask;
}
