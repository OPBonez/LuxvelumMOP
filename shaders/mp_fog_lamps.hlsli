static const int kMostLamps = 8;
static const int kRegistersPerLamp = 3;
static const int kMostSteps = 32;
static const int kNearSamples = 4;
static const int kFarSamples = 2;
static const float kLampClearance = 50.0;
static const float kLampCore = 1.0;
static const float2 kNearGauss[kNearSamples] = {{0.0694318, 0.1739274},
                                                {0.3300095, 0.3260726},
                                                {0.6699905, 0.3260726},
                                                {0.9305682, 0.1739274}};
static const float2 kFarGauss[kFarSamples] = {{0.2113249, 0.5}, {0.7886751, 0.5}};

cbuffer FogLamps : register(b2)
{
    float4 lampControl;
    float4 lamps[kMostLamps * kRegistersPerLamp];
};

struct Lamp
{
    float3 position;
    float radius;
    float3 colour;
    float3 attenuation;
};

Lamp LoadLamp(int index)
{
    int first = index * kRegistersPerLamp;
    Lamp lamp;
    lamp.position = lamps[first].xyz;
    lamp.radius = lamps[first].w;
    lamp.colour = lamps[first + 1].rgb;
    lamp.attenuation = lamps[first + 2].xyz;
    return lamp;
}

int LampCount()
{
    return (int)lampControl.x;
}

float LampPhase(float cosine)
{
    float g = lampControl.y;
    float ratio = (1.0 - g) / sqrt(max(1.0 + g * g - 2.0 * g * cosine, 1.0e-6));
    return ratio * ratio * ratio;
}

float LampLayerStart(float start)
{
    return start < kLampClearance ? 0.0 : start;
}

float HazeAt(float haze[kMostSteps], float distance, float travelled, int steps)
{
    float place = clamp(steps * sqrt(saturate(distance / travelled)) - 0.5, 0.0, steps - 1.0);
    int before = min((int)place, steps - 2);
    return lerp(haze[before], haze[before + 1], place - before);
}

float LampLight(Lamp lamp, float apart, float towards)
{
    float falloff =
        1.0 / max(lamp.attenuation.x + lamp.attenuation.y * apart + lamp.attenuation.z * apart * apart, 1.0);
    return falloff * saturate((lamp.radius - apart) * 4.0 / lamp.radius) * LampPhase(towards / max(apart, 1.0e-3));
}

float Stretch(float x, float core)
{
    return log((x + sqrt(x * x + core * core)) / core);
}

float LampSample(float haze[kMostSteps], Lamp lamp, float2 span, float2 gauss, float core, float besideSquared,
                 float abeam, float side, float travelled, int steps)
{
    float stretched = lerp(span.x, span.y, gauss.x);
    float grown = exp(stretched);
    float along = 0.5 * core * (grown - 1.0 / grown);
    float widening = 0.5 * core * (grown + 1.0 / grown);
    float apart = sqrt(besideSquared + along * along);
    return gauss.y * (span.y - span.x) * widening * LampLight(lamp, apart, -side * along) *
           HazeAt(haze, abeam + side * along, travelled, steps);
}

float3 LampGlow(float haze[kMostSteps], float3 direction, float travelled, int steps)
{
    float3 glow = 0.0;
    [loop] for (int index = 0; index < LampCount(); ++index)
    {
        Lamp lamp = LoadLamp(index);
        float abeam = dot(lamp.position, direction);
        float besideSquared = max(dot(lamp.position, lamp.position) - abeam * abeam, 0.0);
        float halfChord = sqrt(max(lamp.radius * lamp.radius - besideSquared, 0.0));
        float from = max(abeam - halfChord, 0.0);
        float to = min(abeam + halfChord, travelled);
        [branch] if (halfChord > 0.0 && to > from)
        {
            float core = sqrt(besideSquared + kLampCore * kLampCore);
            float amount = 0.0;
            [branch] if (from < abeam)
            {
                float2 span = float2(Stretch(max(abeam - to, 0.0), core), Stretch(abeam - from, core));
                [unroll] for (int near = 0; near < kNearSamples; ++near)
                {
                    amount += LampSample(haze, lamp, span, kNearGauss[near], core, besideSquared, abeam, -1.0,
                                         travelled, steps);
                }
            }
            [branch] if (to > abeam)
            {
                float2 span = float2(Stretch(max(from - abeam, 0.0), core), Stretch(to - abeam, core));
                [unroll] for (int far = 0; far < kFarSamples; ++far)
                {
                    amount += LampSample(haze, lamp, span, kFarGauss[far], core, besideSquared, abeam, 1.0,
                                         travelled, steps);
                }
            }
            glow += lamp.colour * amount;
        }
    }
    return glow;
}
