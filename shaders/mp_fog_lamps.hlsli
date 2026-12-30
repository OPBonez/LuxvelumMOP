static const int kMostLamps = 8;
static const int kRegistersPerLamp = 2;
static const float kLampClearance = 50.0;
static const int kHazeKnots = 8;
static const float kLampFarthest = 423.0;
static const float kTableYards = 200.0;
static const float2 kTableCells = float2(128.0, 64.0);
static const float2 kTableTexels = float2(257.0, 65.0);
static const float kLeastLampLight = 1.0e-5;

Texture2D<float2> LampTable : register(t4);

cbuffer FogLamps : register(b2)
{
    float4 lampControl;
    float4 lamps[kMostLamps * kRegistersPerLamp];
};

struct Lamp
{
    float3 position;
    float radiusSquared;
    float3 colour;
    float distanceSquared;
};

struct LampHaze
{
    float4 nearer;
    float4 farther;
    float stepsPerKnot;
    float knotsPerRoot;
};

Lamp LoadLamp(int index)
{
    int first = index * kRegistersPerLamp;
    Lamp lamp;
    lamp.position = lamps[first].xyz;
    lamp.radiusSquared = lamps[first].w;
    lamp.colour = lamps[first + 1].rgb;
    lamp.distanceSquared = lamps[first + 1].w;
    return lamp;
}

int LampCount()
{
    return (int)lampControl.x;
}

float LampLayerStart(float start)
{
    return start < kLampClearance ? 0.0 : start;
}

LampHaze NoHaze(float travelled, float steps)
{
    LampHaze haze;
    haze.nearer = 0.0;
    haze.farther = 0.0;
    haze.stepsPerKnot = max(ceil(steps * sqrt(saturate(kLampFarthest / travelled)) / kHazeKnots), 1.0);
    haze.knotsPerRoot = steps / (haze.stepsPerKnot * sqrt(travelled));
    return haze;
}

void KeepHaze(inout LampHaze haze, int step, float amount)
{
    float knot = floor((step + 0.5) / haze.stepsPerKnot);
    float share = amount / haze.stepsPerKnot;
    haze.nearer += (knot == float4(0.0, 1.0, 2.0, 3.0)) * share;
    haze.farther += (knot == float4(4.0, 5.0, 6.0, 7.0)) * share;
}

float HazeAt(LampHaze haze, float distance)
{
    float place = clamp(haze.knotsPerRoot * sqrt(max(distance, 0.0)) - 0.5, 0.0, kHazeKnots - 1.0);
    return dot(haze.nearer, saturate(1.0 - abs(place - float4(0.0, 1.0, 2.0, 3.0)))) +
           dot(haze.farther, saturate(1.0 - abs(place - float4(4.0, 5.0, 6.0, 7.0))));
}

float2 LampLightUpTo(float along, float row)
{
    float column = kTableCells.x * (1.0 + sign(along) * sqrt(saturate(abs(along) / kTableYards)));
    float2 held = LampTable.SampleLevel(WrapSampler, float2((column + 0.5) / kTableTexels.x, row), 0.0);
    return float2(held.x * lampControl.y, lampControl.z + held.y * lampControl.w);
}

float3 LampGlow(LampHaze haze, float3 direction, float travelled)
{
    float3 glow = 0.0;
    [loop] for (int index = 0; index < LampCount(); ++index)
    {
        Lamp lamp = LoadLamp(index);
        float abeam = dot(lamp.position, direction);
        float besideSquared = max(lamp.distanceSquared - abeam * abeam, 0.0);
        float halfChord = sqrt(max(lamp.radiusSquared - besideSquared, 0.0));
        float from = max(-halfChord, -abeam);
        float to = min(halfChord, travelled - abeam);
        [branch] if (to > from)
        {
            float row = (kTableCells.y * sqrt(sqrt(besideSquared) / kTableYards) + 0.5) / kTableTexels.y;
            float2 light = LampLightUpTo(to, row) - LampLightUpTo(from, row);
            float middle = clamp(light.y / max(light.x, kLeastLampLight), from, to);
            glow += lamp.colour * (max(light.x, 0.0) * HazeAt(haze, abeam + middle));
        }
    }
    return glow;
}
