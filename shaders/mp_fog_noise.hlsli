static const int kRegistersPerNoise = 4;
static const float kPatchTexels = 32.0;
static const float kBankTexels = 64.0;
static const float kFootprintPerStep = 0.5;
static const float kLongestPatchStep = 12.0;
static const float kMeanBank = 0.5;
static const float kLongestBankStep = 0.5;
static const float kCurveContrast = 20.0;
static const float kCurveShape = (kCurveContrast - 1.0) / (2.0 - kCurveContrast);

Texture3D<float> PatchVolume : register(t2);
Texture3D<float> BankVolume : register(t3);
SamplerState WrapSampler : register(s0);

cbuffer FogNoise : register(b1)
{
    float4 patches;
    float4 layerNoise[kMostLayers * kRegistersPerNoise];
};

float LevelFor(float stepLength, float texelsPerYard)
{
    return log2(max(kFootprintPerStep * stepLength * texelsPerYard, 1.0));
}

bool PatchesShow(float stepLength)
{
    return patches.x > 0.0 && stepLength * patches.y < kLongestPatchStep;
}

float PatchDensity(float3 position, float stepLength)
{
    float density = 1.0;
    [branch] if (PatchesShow(stepLength))
    {
        float3 uv = (position - float3(patches.zw, 0.0)) * (patches.y / kPatchTexels) + 0.5 / kPatchTexels;
        float coarse = PatchVolume.SampleLevel(WrapSampler, uv, LevelFor(stepLength, patches.y));
        uv = uv * 2.0 + float3(36.5, 16.5, 52.5) / kPatchTexels;
        float fine = PatchVolume.SampleLevel(WrapSampler, uv, LevelFor(stepLength, patches.y * 2.0));
        density = 1.0 + saturate(patches.x) * (coarse * (4.0 / 3.0) + fine * (2.0 / 3.0) - 1.0);
    }
    return density;
}

float BankOctave(float4 octave, float3 position, float stepLength)
{
    float noise = kMeanBank;
    [branch] if (stepLength * octave.w < kLongestBankStep)
    {
        float3 tile = frac((position - octave.xyz) * octave.w);
        noise = BankVolume.SampleLevel(WrapSampler, tile, LevelFor(stepLength, octave.w * kBankTexels));
    }
    return noise;
}

float BankCurve(float x)
{
    float nearest = min(x, 1.0 - x);
    float curve = nearest * nearest * (kCurveShape + 1.0) / (nearest + kCurveShape * 0.5);
    return x < 0.5 ? curve : 1.0 - curve;
}

float BankPresence(int layer)
{
    return layerNoise[layer * kRegistersPerNoise + 2].a;
}

float3 BankFade(int layer)
{
    return layerNoise[layer * kRegistersPerNoise + 2].rgb;
}

float BankDensity(int layer, float3 position, float stepLength, bool shows)
{
    float density = lerp(1.0, kMeanBank, BankPresence(layer));
    [branch] if (shows && BankPresence(layer) > 0.0)
    {
        int first = layer * kRegistersPerNoise;
        float2 weights = layerNoise[first + 3].xy;
        float noise = weights.x * BankOctave(layerNoise[first], position, stepLength) +
                      weights.y * BankOctave(layerNoise[first + 1], position, stepLength);
        density = lerp(1.0, BankCurve(saturate(noise)), BankPresence(layer));
    }
    return density;
}
