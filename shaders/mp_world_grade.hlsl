#include "vf_pixel_noise.hlsli"

cbuffer WorldGrade : register(b0)
{
    float4 grade;
    float4 curve[8];
};

Texture2D<float4> UngradedScene : register(t0);

static const float kCurveEntries = 32.0;
static const float kContrastPivot = 0.5;

float CurveStrength()
{
    return grade.x;
}

float WorldContrast()
{
    return grade.y;
}

float WorldBrightness()
{
    return grade.z;
}

float WorldInverseGamma()
{
    return grade.w;
}

float CurveEntry(uint index)
{
    return curve[index >> 2][index & 3];
}

float GradedChannel(float value)
{
    float position = saturate(value) * (kCurveEntries - 1.0);
    uint lower = (uint)position;
    uint upper = min(lower + 1, (uint)kCurveEntries - 1);
    return lerp(CurveEntry(lower), CurveEntry(upper), position - lower);
}

float3 Graded(float3 colour)
{
    return float3(GradedChannel(colour.r), GradedChannel(colour.g), GradedChannel(colour.b));
}

float3 ContrastedAroundThePivot(float3 colour)
{
    float3 shade = saturate(colour);
    float3 darker = kContrastPivot * pow(abs(shade / kContrastPivot), WorldContrast());
    float3 lighter = 1.0 - (1.0 - kContrastPivot) * pow(abs((1.0 - shade) / (1.0 - kContrastPivot)), WorldContrast());
    return shade < kContrastPivot ? darker : lighter;
}

float3 AdjustedForTheWorldImage(float3 colour)
{
    float3 brightened = saturate(ContrastedAroundThePivot(colour) + WorldBrightness());
    return pow(abs(brightened), WorldInverseGamma());
}

float4 main(float4 position : SV_Position) : SV_Target
{
    float3 scene = UngradedScene.Load(int3(int2(position.xy), 0)).rgb;
    float3 graded = lerp(scene, Graded(scene), CurveStrength());
    return float4(DitheredForDisplay(AdjustedForTheWorldImage(graded), position.xy), 1.0);
}
