#include "mp_fog_frame.hlsli"
#include "mp_light_shadow_frame.hlsli"

static const int kTaps = 20;
static const uint kPattern = 4;
static const float kGoldenAngle = 2.39996323;
static const float kLightRadiusPerHeight = 0.03;
static const float kLeastForwardLight = 0.02;
static const float kOpen = 1.0e9;
static const float kLastShare = 0.998;
static const float kInFront = 0.98;
static const float kClearance = 1.02;
static const float kClearanceYards = 1.0;
static const float kSoftness = 0.1;
static const float4 kNearSlices = kFirstSlice * float4(1.0, 2.0, 4.0, 8.0);
static const float4 kFarSlices = kFirstSlice * float4(16.0, 32.0, 64.0, 128.0);

struct Slices
{
    float4 distance;
    float4 behind;
    float4 blocked;
};

float SceneAt(float2 clip)
{
    float2 pixel = clamp(float2(clip.x * 0.5 + 0.5, 0.5 - clip.y * 0.5) * screen.xy, 0.5, screen.xy - 0.5);
    float depth = DepthBuffer.Load(int3(int2(pixel), 0));
    return depth >= screen.w ? kOpen : ForwardDistance(depth);
}

Slices StartAt(float4 distances, float surface)
{
    Slices slices;
    slices.distance = min(distances, surface);
    slices.behind = surface;
    slices.blocked = 0.0;
    return slices;
}

void Cross(inout Slices slices, float surface, float share)
{
    slices.behind = slices.distance >= surface * kInFront ? slices.behind : surface;
    float4 reached = slices.distance / (1.0 - share);
    float4 past = (reached - slices.behind * kClearance - kClearanceYards) /
                  (slices.behind * kSoftness + kClearanceYards);
    slices.blocked = max(slices.blocked, slices.behind < kOpen ? saturate(past) : 0.0);
}

float ShareInsideTheScreen(float2 from, float2 to)
{
    float2 way = to - from;
    float2 edge = (sign(way) - from) / (abs(way) > 1.0e-5 ? way : 1.0e-5);
    float2 share = abs(way) > 1.0e-5 ? edge : 1.0;
    return clamp(min(share.x, share.y), 0.0, kLastShare);
}

SlicedShadow main(float4 position : SV_Position)
{
    SlicedShadow shadow;
    shadow.nearer = 0.0;
    shadow.farther = 0.0;
    float3 light = float3(dot(lightDirection.xyz, cameraRight.xyz), dot(lightDirection.xyz, cameraUp.xyz),
                          dot(lightDirection.xyz, cameraForward.xyz));
    [branch] if (light.z > kLeastForwardLight)
    {
        uint2 cell = uint2(position.xy) % kPattern;
        uint turn = (cell.x * 5 + cell.y * 7 + (cell.x * cell.y) * 2) % (kPattern * kPattern);
        float jitter = (((cell.x ^ cell.y) & 1) * 8 + (cell.y & 1) * 4 + (((cell.x ^ cell.y) >> 1) & 1) * 2 +
                        ((cell.y >> 1) & 1) + 0.5) / (kPattern * kPattern);
        float sine;
        float cosine;
        sincos(turn * kGoldenAngle, sine, cosine);
        float2 disc = float2(cosine, sine) * (sqrt((turn + 0.5) / (kPattern * kPattern)) * kLightRadiusPerHeight * 2.0);
        disc.x *= screen.y / screen.x;
        float2 towards = light.xy / light.z * projection.xy + disc;
        float2 uv = position.xy * kShadowScale / screen.xy;
        float2 from = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
        float inside = ShareInsideTheScreen(from, towards);
        float surface = SceneAt(from);
        Slices nearer = StartAt(kNearSlices, surface);
        Slices farther = StartAt(kFarSlices, surface);
        [loop] for (int tap = 0; tap <= kTaps; ++tap)
        {
            float share = inside * min((tap + jitter) / kTaps, 1.0);
            float met = SceneAt(lerp(from, towards, share));
            Cross(nearer, met, share);
            Cross(farther, met, share);
        }
        shadow.nearer = nearer.blocked;
        shadow.farther = farther.blocked;
    }
    return shadow;
}
