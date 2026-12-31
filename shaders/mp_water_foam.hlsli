#ifndef MP_WATER_FOAM_HLSLI
#define MP_WATER_FOAM_HLSLI

#include "mp_water_types.hlsli"

Texture2DArray<float> FoamPatterns : register(t19);
Texture2DArray<float4> ColouredFoam : register(t20);
SamplerState TileSampler : register(s5);

static const float kFoamOrigin = 17066.666;
static const float kFoamPerYard = 0.001875;
static const float kFoamPerSlope = 0.001;
static const float kLeastFoamFade = 1.0e-4;
static const float kShoreYardsPerDepth = 4.0;
static const float kFoamGamma = 2.2;
static const float kFoamRoughness = 0.8;
static const float kFoamStateGain = 10.0;
static const float kFoamWrap = 0.25;
static const float kFoamCrestSharpness = 8.0;
static const float kLeastLit = 1.0e-5;
static const float kFoamEaseYards = 0.6;
static const float kFoamWidening = 3.0;

struct FoamPlace
{
    float2 uv;
    float2 alongX;
    float2 alongY;
    float state;
    float column;
    float path;
    float softness;
};

FoamPlace FoamPlaceAt(float2 place, float2 rise, float2 alongX, float2 alongY)
{
    FoamPlace foam;
    foam.uv = (kFoamOrigin - place.yx) * kFoamPerYard + rise * kFoamPerSlope;
    foam.alongX = -alongX.yx * kFoamPerYard;
    foam.alongY = -alongY.yx * kFoamPerYard;
    foam.state = 0.0;
    foam.column = 0.0;
    foam.path = 0.0;
    foam.softness = 0.0;
    return foam;
}

float FoamFade(float distance, float reach)
{
    float t = saturate(1.0 - distance / max(reach, kLeastFoamFade));
    float eased = t * t * (3.0 - 2.0 * t);
    eased *= eased;
    return eased * eased;
}

float4 FoamLayer(float pattern, FoamPlace place, float scale, float2 drift)
{
    float4 foam = 0.0;
    [branch] if (pattern >= 0.0)
    {
        float2 uv = place.uv * scale + drift;
        float2 alongX = place.alongX * scale;
        float2 alongY = place.alongY * scale;
        float4 low = waterFoamTints[(int)pattern * 2];
        float4 high = waterFoamTints[(int)pattern * 2 + 1];
        foam.a = FoamPatterns.SampleGrad(TileSampler, float3(uv, pattern), alongX, alongY);
        foam.rgb = lerp(low.rgb, high.rgb, foam.a);
        [branch] if (high.w >= 0.0)
        {
            float3 own = ColouredFoam.SampleGrad(TileSampler, float3(uv, high.w), alongX, alongY).rgb;
            foam.rgb = pow(max(own, 0.0), kFoamGamma);
        }
    }
    return foam;
}

float4 FoamOfType(int type, FoamPlace place)
{
    float4 shore = FoamRow(type, 0);
    float4 deep = FoamRow(type, 1);
    float4 wave = FoamRow(type, 2);
    float4 patterns = FoamRow(type, 3);
    float4 drift = FoamRow(type, 4);
    float4 deepDrift = FoamRow(type, 5);
    float wider = 1.0 + kFoamWidening * place.softness;
    float eased = smoothstep(0.0, max(kFoamEaseYards * place.softness, kLeastFoamFade), place.column);
    eased = (place.softness > 0.0 ? eased : 1.0) / (1.0 + place.softness);
    float shoreWeight = eased * shore.x * FoamFade(place.column * kShoreYardsPerDepth, shore.z * wider);
    float deepWeight = eased * deep.x * FoamFade(place.path, deep.z * wider);
    float4 foam = 0.0;
    [branch] if (place.state * wave.w > 0.0)
    {
        float root = sqrt(place.state);
        foam = FoamLayer(patterns.x, place, wave.x, drift.xy) * pow(place.state, 4.5);
        foam += FoamLayer(patterns.y, place, wave.y, drift.xy) * place.state * root;
        foam += FoamLayer(patterns.z, place, wave.z, drift.xy) * root;
        foam = saturate(foam) * wave.w;
    }
    [branch] if (shoreWeight > 0.0)
    {
        foam += shoreWeight * FoamLayer(shore.w, place, shore.y, drift.zw);
    }
    [branch] if (deepWeight > 0.0)
    {
        foam += deepWeight * FoamLayer(deep.w, place, deep.y, deepDrift.xy);
    }
    return saturate(foam);
}

float4 FoamAt(TypeMix mix, FoamPlace place)
{
    float4 foam = 0.0;
    [unroll] for (int corner = 0; corner < 4; ++corner)
    {
        float weight = 0.0;
        bool counted = false;
        [unroll] for (int other = 0; other < 4; ++other)
        {
            bool same = mix.types[other] == mix.types[corner];
            weight += same ? mix.weights[other] : 0.0;
            counted = counted || (same && other < corner);
        }
        [branch] if (!counted && weight > 0.0)
        {
            foam += weight * FoamOfType(mix.types[corner], place);
        }
    }
    return foam;
}

float3 FoamLight(float4 marks, float3 vertexLight, float3 normal, float state)
{
    float3 towards = waterBody.xyz;
    float lit = clamp(dot(normal, towards), kLeastLit, 1.0);
    float crest = saturate(state * kFoamStateGain);
    crest = saturate(crest * crest * (3.0 - 2.0 * crest) * towards.z);
    float wrapped = saturate(lit + kFoamWrap * saturate(towards.z));
    float diffuse = lerp(wrapped, pow(lit, kFoamCrestSharpness), crest) * waterSun.w;
    float3 light = IsInRoom(marks) ? vertexLight : waterFoamAmbient.rgb + waterFoamSun.rgb * diffuse;
    return pow(saturate(light), kFoamGamma);
}

#endif
