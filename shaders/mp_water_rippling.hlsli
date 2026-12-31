#ifndef MP_WATER_RIPPLING_HLSLI
#define MP_WATER_RIPPLING_HLSLI

#include "mp_water_client.hlsli"
#include "mp_water_current.hlsli"
#include "mp_water_types.hlsli"

Texture2D NearRipples : register(t4);
Texture2D FarRipples : register(t8);
Texture2DArray<float4> WaveMaps : register(t17);
Texture2DArray<float2> WaveFoam : register(t18);
SamplerState NearRippleSampler : register(s4);
SamplerState FarRippleSampler : register(s8);

static const float kPi = 3.14159265;
static const float kShallowWaves = 800.0;
static const float kMostTanh = 10.0;
static const float kCurrentWaveBoost = 20.0;

struct RippledVertex
{
    WaterVertex water;
    float4 rippleWindows : TEXCOORD7;
    float3 light : COLOR0;
};

struct WaveSum
{
    float4 moments;
    float2 foam;
    float count;
};

struct Waves
{
    float2 rise;
    float variance;
    float tilt;
    float foam;
    float oxygen;
};

float RippleHeight(Texture2D ripples, SamplerState look, float2 uv, float blend)
{
    float2 heights = ripples.Sample(look, uv).xy;
    return lerp(heights.y, heights.x, blend);
}

float2 RippleSlope(Texture2D ripples, SamplerState look, float2 uv, float2 texel, float blend)
{
    float here = RippleHeight(ripples, look, uv, blend);
    float2 rise = float2(RippleHeight(ripples, look, uv + float2(texel.x, 0.0), blend),
                         RippleHeight(ripples, look, uv + float2(0.0, texel.y), blend)) - here;
    rise *= client[28].w;
    float2 fromCentre = abs(uv * 2.0 - 1.0);
    bool inside = max(fromCentre.x, fromCentre.y) < 1.0 - max(texel.x, texel.y);
    return inside ? rise / sqrt((1.0 + rise.x * rise.x) * (1.0 + rise.y * rise.y)) : 0.0;
}

float2 RippleRise(RippledVertex vertex)
{
    float2 near = RippleSlope(NearRipples, NearRippleSampler, vertex.rippleWindows.xy, client[29].xy, client[31].x);
    float2 far = RippleSlope(FarRipples, FarRippleSampler, vertex.rippleWindows.zw, client[30].xy, client[31].y);
    return -(near + far) * (client[23].z * client[23].y);
}

float DeepShare(float scale, float column)
{
    float shallow = kShallowWaves * scale * scale;
    return saturate(lerp(shallow, 1.0, tanh(min(4.0 * kPi * column * scale, kMostTanh))));
}

WaveSum WavesSummed(WaterLook look, float2 place, float2 alongX, float2 alongY, float column)
{
    WaveSum sum = (WaveSum)0;
    [unroll] for (int pattern = 0; pattern < 4 * kWaveRows; ++pattern)
    {
        float share = look.waves[pattern / 4][pattern % 4];
        [branch] if (share > 0.0)
        {
            float scale = waterWaveScales[pattern / 4][pattern % 4];
            float weight = share * DeepShare(scale, column);
            float3 uv = float3(place * scale, pattern);
            sum.moments += weight * WaveMaps.SampleGrad(TileSampler, uv, alongX * scale, alongY * scale);
            sum.foam += weight * WaveFoam.SampleLevel(TileSampler, uv, 0.0);
            sum.count += share;
        }
    }
    return sum;
}

Waves WavesAt(WaterLook look, Current current, float2 alongX, float2 alongY, float column)
{
    WaveSum sum = WavesSummed(look, current.first, alongX, alongY, column);
    [branch] if (current.speed > 0.0)
    {
        WaveSum second = WavesSummed(look, current.second, alongX, alongY, column);
        float boost = 1.0 + kCurrentWaveBoost * current.speed;
        sum.moments = lerp(sum.moments, second.moments, current.secondShare) *
                      float4(boost, boost, boost * boost, boost * boost);
        sum.foam = lerp(sum.foam, second.foam, current.secondShare) * boost;
    }
    float count = max(sum.count, 1.0);
    float4 moments = sum.moments / count;
    Waves waves;
    waves.rise = sum.moments.xy;
    waves.variance = 0.5 * max(moments.z - dot(moments.xy, moments.xy), 0.0);
    waves.tilt = sqrt(moments.w / (moments.w + 1.0));
    waves.foam = max(sum.foam.x, 0.0);
    waves.oxygen = sum.foam.y;
    return waves;
}

#endif
