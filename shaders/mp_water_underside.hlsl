#include "mp_water_rippling.hlsli"

static const float kGamma = 2.2;
static const float kHighlightKnee = 0.8;
static const float kDeepColumn = 1000.0;
static const float kUndersideWaviness = 0.4;
static const float kGrazingShade = 0.25;
static const float kShadeRise = 0.5;
static const float kKeptYards = 3.0;

float Phase(float g, float cosine)
{
    float ratio = (1.0 - g) / sqrt(max(1.0 + g * g - 2.0 * g * cosine, 1.0e-6));
    return ratio * ratio * ratio;
}

float3 DeepWater(float3 direction)
{
    float cosine = dot(direction, waterBelowLight.xyz);
    float3 light = 0.0;
    [unroll] for (int layer = 0; layer < kBelowLayers; ++layer)
    {
        light += waterBelowOwn[layer].rgb + waterBelowSunlit[layer].rgb * Phase(waterBelowOwn[layer].w, cosine);
    }
    return light;
}

float3 AsTheFogShows(float3 light)
{
    float span = 1.0 - kHighlightKnee;
    float3 above = kHighlightKnee + span * (1.0 - exp((kHighlightKnee - light) / span));
    float3 rolled = light <= kHighlightKnee ? light : above;
    float3 onScreen = pow(max(rolled, 0.0), 1.0 / kGamma);
    return 2.0 * onScreen / (1.0 + sqrt(1.0 + 4.0 * waterBelowLight.w * onScreen));
}

float4 main(RippledVertex vertex) : SV_Target
{
    float3 fromCamera = vertex.water.fromCamera;
    float3 direction = normalize(fromCamera);
    WaterLook look = LookOf(TypesAt(client[17].xyz + fromCamera, client[23]));
    Current current = CurrentAt(client[17].xy + fromCamera.xy, fromCamera.xy, client[23]);
    Waves waves = WavesAt(look, current, ddx(fromCamera.xy), ddy(fromCamera.xy), kDeepColumn);
    float2 rise = (waves.rise + RippleRise(vertex)) * kUndersideWaviness;
    float3 normal = normalize(float3(-rise, 1.0));
    float shade = lerp(kGrazingShade, 1.0, smoothstep(0.0, kShadeRise, dot(direction, normal)));
    float3 mirrored = AsTheFogShows(DeepWater(reflect(direction, normal)) * shade);
    float3 behind = SceneBelow.SampleLevel(SceneSampler, ScreenPlace(vertex.water.clip), 0.0).rgb;
    return float4(lerp(behind, mirrored, saturate(WaterYards(vertex.water) - kKeptYards)), 1.0);
}
