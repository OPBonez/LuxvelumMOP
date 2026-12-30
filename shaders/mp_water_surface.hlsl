#include "mp_water_client.hlsli"
#include "mp_water_types.hlsli"

Texture2D CoarseScene : register(t1);
Texture2D MirroredScene : register(t3);
Texture2D NearRipples : register(t4);
Texture2D WaveSlopes : register(t5);
Texture2D ShoreFoam : register(t7);
Texture2D FarRipples : register(t8);
SamplerState CoarseSampler : register(s1);
SamplerState MirrorSampler : register(s3);
SamplerState NearRippleSampler : register(s4);
SamplerState WaveSampler : register(s5);
SamplerState FoamSampler : register(s7);
SamplerState FarRippleSampler : register(s8);

struct RippledVertex
{
    WaterVertex water;
    float4 rippleWindows : TEXCOORD7;
    float3 light : COLOR0;
};

static const float kPi = 3.14159265;
static const float kGamma = 2.2;
static const float kWaterF0 = 0.02;
static const float kRoughness = 0.3;
static const float kFinerWaves = 1.4;
static const float kCoarserWaves = 2.0;
static const float kCoarseNear = 0.2;
static const float kCoarsePerYard = 0.001;
static const float kRefractionPerSlopeYard = 0.005;
static const float kMostRefractionYards = 50.0;
static const float kShorePerYard = 2.0;
static const float kSunFadePerYard = 0.005;
static const float kColourMix = 0.5;
static const float kCoarseReach = 20.0;
static const float kMirrorReach = 128.0;
static const float kFoamYards = 0.4;
static const float kFoamFarYards = 150.0;

float3 Linear(float3 encoded)
{
    return pow(max(encoded, 0.0), kGamma);
}

float3 Encoded(float3 light)
{
    return pow(max(light, 0.0), 1.0 / kGamma);
}

float3 KeepHue(float3 colour)
{
    return colour / max(1.0, max(colour.r, max(colour.g, colour.b)));
}

float Fresnel(float cosine)
{
    return kWaterF0 + (1.0 - kWaterF0) * pow(1.0 - saturate(cosine), 5.0);
}

float EnvironmentShare(float cosine)
{
    float4 r = kRoughness * float4(-1.0, -0.0275, -0.572, 0.022) + float4(1.0, 0.0425, 1.04, -0.04);
    float edge = min(r.x * r.x, exp2(-9.28 * cosine)) * r.x + r.y;
    float2 scaleAndBias = float2(-1.04, 1.04) * edge + r.zw;
    return kWaterF0 * scaleAndBias.x + scaleAndBias.y;
}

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

float2 SlopeAt(RippledVertex vertex, float distance)
{
    float2 coarse = WaveSlopes.Sample(WaveSampler, vertex.water.ripples.xy).xy +
                    WaveSlopes.Sample(WaveSampler, vertex.water.ripples.zw).xy - 1.0;
    float2 fine = WaveSlopes.Sample(WaveSampler, vertex.water.swell.xy).xy +
                  WaveSlopes.Sample(WaveSampler, vertex.water.swell.zw).xy - 1.0;
    float2 slope = lerp(fine * kFinerWaves, coarse * kCoarserWaves, min(kCoarseNear + distance * kCoarsePerYard, 1.0));
    slope *= client[23].w;
    slope /= sqrt(1.0 + dot(slope, slope));
    float2 near = RippleSlope(NearRipples, NearRippleSampler, vertex.rippleWindows.xy, client[29].xy, client[31].x);
    float2 far = RippleSlope(FarRipples, FarRippleSampler, vertex.rippleWindows.zw, client[30].xy, client[31].y);
    return (slope + (near + far) * client[23].z) * client[23].y;
}

float3 Projected(float3 fromCamera)
{
    return fromCamera.x * client[13].xyw + fromCamera.y * client[14].xyw + fromCamera.z * client[15].xyw +
           client[16].xyw;
}

float3 Reflected(float3 fromCamera, float3 direction, float3 normal)
{
    float facing = saturate((dot(direction, normal) + 1.0) * 0.45 + 0.1);
    float3 back = float3(-normal.xy, 0.0) - direction;
    float3 coarseClip = Projected(fromCamera + lerp(direction, back, facing) * kCoarseReach);
    float2 coarseUv = float2(coarseClip.x, -coarseClip.y) / coarseClip.z * 0.5 + 0.5;
    float3 colour = CoarseScene.Sample(CoarseSampler, coarseUv).rgb;
#if MIRROR
    float3 bounced = reflect(direction, normal);
    float3 mirrorClip = Projected(fromCamera + bounced * kMirrorReach);
    float2 place = mirrorClip.xy / mirrorClip.z;
    float2 inside = saturate(1.0 - place * place);
    float share = inside.x * inside.y * saturate(1.0 - bounced.z * bounced.z / 0.75);
    float3 mirrored = MirroredScene.Sample(MirrorSampler, place * client[26].xy + client[26].zw).rgb;
    colour = lerp(colour, mirrored, share);
#endif
    return Linear(colour);
}

struct Below
{
    float3 colour;
    float yards;
    float straightYards;
};

Below Refracted(float2 uv, float2 slope, float surface)
{
    float straight = GroundDepth.SampleLevel(GroundSampler, uv, 0.0).x;
    float2 bent = uv + slope * kRefractionPerSlopeYard * clamp(straight - surface, 0.0, kMostRefractionYards);
    float bentDepth = GroundDepth.SampleLevel(GroundSampler, bent, 0.0).x;
    bool blocked = bentDepth < surface;
    Below below;
    below.colour = Linear(SceneBelow.SampleLevel(SceneSampler, blocked ? uv : bent, 0.0).rgb);
    below.straightYards = max(straight - surface, 0.0);
    below.yards = blocked ? below.straightYards : max(bentDepth - surface, 0.0);
    return below;
}

float3 Scattered(WaterLook look, WaterLight light, float3 toCamera, float cosine, float slope, float distance,
                 float3 kept)
{
    float g = look.anisotropy;
    float toward = -dot(toCamera, light.direction);
    float phase = (1.0 - g * g) / pow(max(1.0 + g * g - 2.0 * g * toward, 1.0e-6), 1.5);
    float forward = sqrt(slope / (slope + 1.0)) * (cosine * cosine * look.intensities.x + look.intensities.y);
    float normaliser = 1.0 / max(1.0, look.intensities.z + forward);
    float3 sun = light.sun * kPi;
    float3 direct = forward * phase / (4.0 * kPi) * normaliser * sun;
    float3 around = exp(-kSunFadePerYard * distance) / (4.0 * kPi) * sun + light.sky;
    return (1.0 - kept) * (direct + look.intensities.z * around) * lerp(look.trough, look.crest, kColourMix);
}

float3 Foam(RippledVertex vertex, float3 normal, float yards, float distance)
{
#if FOAM
    float edge = saturate(yards / kFoamYards);
    float share = 1.0 - edge * edge * (3.0 - 2.0 * edge);
    float3 foam = ShoreFoam.Sample(FoamSampler, vertex.water.foam.xy - normal.xy).rgb +
                  ShoreFoam.Sample(FoamSampler, vertex.water.foam.zw + normal.yx * 0.2).rgb;
    return foam * saturate(vertex.light) * (share * client[28].y * normal.z * (1.1 - min(distance / kFoamFarYards, 1.0)));
#else
    return 0.0;
#endif
}

float4 main(RippledVertex vertex) : SV_Target
{
    float3 fromCamera = vertex.water.fromCamera;
    float distance = length(fromCamera);
    float3 direction = fromCamera / distance;
    float surface = ViewDepth(fromCamera);

    float2 slope = SlopeAt(vertex, distance);
    float3 normal = normalize(float3(vertex.water.normal.xy + slope, vertex.water.normal.z));
    float cosine = clamp(-dot(direction, normal), 1.0e-3, 1.0);

    WaterLook look = LookAt(client[17].xyz + fromCamera, client[23]);
    WaterLight light = LightOn(client[23], vertex.light);
    Below below = Refracted(ScreenPlace(vertex.water.clip), slope, surface);
    float3 kept = exp(-look.absorption * below.yards);

    float3 halfway = normalize(light.direction - direction);
    float leaves = 1.0 - Fresnel(-dot(direction, halfway)) * light.visible;
    float3 colour = kept * below.colour * leaves;
    colour += Scattered(look, light, -direction, cosine, dot(slope, slope), surface, kept);
    colour += Reflected(fromCamera, direction, normal) * (EnvironmentShare(cosine) * look.reflection);

    float3 encoded = Encoded(KeepHue(colour));
    float glint = pow(saturate(dot(normal, halfway)), max(client[4].w, 1.0)) * (1.0 - cosine) * (1.0 - cosine);
    encoded += client[4].rgb * (glint * client[27].w * light.glint);
    encoded += Foam(vertex, normal, below.straightYards, distance);
    encoded = lerp(client[0].rgb, encoded, saturate(vertex.water.clientFog));
    return float4(encoded, saturate(below.straightYards * kShorePerYard));
}
