static const float kTwoPi = 6.28318548;
static const float kPi = 3.14159265;
static const uint kSide = 256;
static const uint kStages = 8;
static const uint kPairs = kSide / 2;
static const float kFlatWaveNumber = 1.0e-16;

cbuffer WavePass : register(b0)
{
    float4 waveSpectrum;
    float4 waveStencil;
    float4 waveFoam;
    float4 waveOxygen;
    uint4 waveTile;
};

float2 Times(float2 a, float2 b)
{
    return float2(a.x * b.x - a.y * b.y, a.x * b.y + a.y * b.x);
}

float2 Conjugate(float2 value)
{
    return float2(value.x, -value.y);
}

float2 TimesMinusI(float2 value)
{
    return float2(value.y, -value.x);
}

#if STAGE == 2

StructuredBuffer<float4> Displacement : register(t0);
RWStructuredBuffer<float2> FoamState : register(u0);
RWTexture2DArray<float4> Surface : register(u1);
RWTexture2DArray<float2> Foam : register(u2);

float3 MovedAt(int2 texel)
{
    uint2 wrapped = (uint2)(texel + (int)kSide) % kSide;
    return Displacement[wrapped.y * kSide + wrapped.x].xyz;
}

float NextFoam(float previous, float jacobian, float3 biasRateDecay)
{
    float injection = max(biasRateDecay.x + 1.0 - jacobian, 0.0);
    float rate = biasRateDecay.y * injection * (1.0 - previous) - biasRateDecay.z * previous;
    return saturate(previous + waveStencil.w * rate);
}

[numthreads(8, 8, 1)] void main(uint3 id : SV_DispatchThreadID)
{
    int2 texel = (int2)id.xy;
    int wide = (int)waveStencil.y;
    float3 alongX = (MovedAt(texel + int2(1, 0)) - MovedAt(texel - int2(1, 0))) * waveStencil.x;
    float3 alongY = (MovedAt(texel + int2(0, 1)) - MovedAt(texel - int2(0, 1))) * waveStencil.x;
    float2 broad = float2(MovedAt(texel + int2(wide, 0)).z - MovedAt(texel - int2(wide, 0)).z,
                          MovedAt(texel + int2(0, wide)).z - MovedAt(texel - int2(0, wide)).z) *
                   waveStencil.z;
    float2 slope = float2(alongX.z, alongY.z);
    float jacobian = (1.0 + alongX.x) * (1.0 + alongY.y) - alongY.x * alongX.y;

    uint place = waveTile.y + id.y * kSide + id.x;
    float2 before = FoamState[place];
    float2 state = float2(NextFoam(before.x, jacobian, waveFoam.xyz), NextFoam(before.y, jacobian, waveOxygen.xyz));
    FoamState[place] = state;
    Foam[uint3(id.xy, waveTile.x)] = state;
    Surface[uint3(id.xy, waveTile.x)] = float4(slope, dot(slope, slope), dot(broad, broad));
}

#else

RWStructuredBuffer<float4> Grid : register(u0);
groupshared float4 lane[kSide];

#if STAGE == 0

StructuredBuffer<float4> Modes : register(t0);

float2 Height(uint2 texel, out float2 direction)
{
    float4 mode = Modes[waveTile.y + texel.y * kSide + texel.x];
    float2 waveNumber = ((float2)texel - 0.5 * kSide) * waveSpectrum.x;
    direction = waveNumber / max(length(waveNumber), kFlatWaveNumber);
    float frequency = floor(mode.w * waveSpectrum.y + 0.5);
    float2 turn;
    sincos(frac(frac(frequency * waveSpectrum.z) + frequency * waveSpectrum.w) * kTwoPi, turn.y, turn.x);
    return Times(mode.xy, turn) + Times(float2(mode.z, -mode.y), Conjugate(turn));
}

float2 Folded(float2 here, float2 mirrored)
{
    return 0.5 * (here + Conjugate(mirrored));
}

float4 Loaded(uint index, uint group)
{
    uint2 texel = uint2(index, group);
    uint2 opposite = (kSide - texel) % kSide;
    float2 direction;
    float2 oppositeDirection;
    float2 height = Height(texel, direction);
    float2 oppositeHeight = Height(opposite, oppositeDirection);
    float2 up = Folded(height, oppositeHeight);
    float2 x = Folded(TimesMinusI(height) * direction.x, TimesMinusI(oppositeHeight) * oppositeDirection.x);
    float2 y = Folded(TimesMinusI(height) * direction.y, TimesMinusI(oppositeHeight) * oppositeDirection.y);
    return float4(up.x - x.y, up.y + x.x, y);
}

void Store(uint index, uint group, float4 value)
{
    Grid[group * kSide + index] = value;
}

#else

float4 Loaded(uint index, uint group)
{
    return Grid[index * kSide + group];
}

void Store(uint index, uint group, float4 value)
{
    float scale = ((index + group) & 1) ? -waveFoam.w : waveFoam.w;
    Grid[index * kSide + group] = float4(value.y, value.z, -value.x, value.w) * scale;
}

#endif

[numthreads(kPairs, 1, 1)] void main(uint3 group : SV_GroupID, uint thread : SV_GroupIndex)
{
    [unroll] for (uint part = 0; part < 2; ++part)
    {
        uint index = thread + part * kPairs;
        lane[reversebits(index) >> (32 - kStages)] = Loaded(index, group.x);
    }
    GroupMemoryBarrierWithGroupSync();
    [unroll] for (uint stage = 0; stage < kStages; ++stage)
    {
        uint span = 1u << stage;
        uint within = thread & (span - 1);
        uint first = ((thread >> stage) << (stage + 1)) | within;
        float2 turn;
        sincos(kPi * within / span, turn.y, turn.x);
        float4 a = lane[first];
        float4 b = lane[first + span];
        b = float4(Times(turn, b.xy), Times(turn, b.zw));
        lane[first] = a + b;
        lane[first + span] = a - b;
        GroupMemoryBarrierWithGroupSync();
    }
    Store(thread, group.x, lane[thread]);
    Store(thread + kPairs, group.x, lane[thread + kPairs]);
}

#endif
