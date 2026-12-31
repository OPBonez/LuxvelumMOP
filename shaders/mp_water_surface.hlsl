#include "mp_water_client.hlsli"
#include "mp_water_current.hlsli"
#include "mp_water_foam.hlsli"
#include "mp_water_types.hlsli"

Texture2D CoarseScene : register(t1);
Texture2D ZoneColours : register(t2);
Texture2D MirroredScene : register(t3);
Texture2D NearRipples : register(t4);
Texture2D FarRipples : register(t8);
Texture2DArray<float4> WaveMaps : register(t17);
Texture2DArray<float2> WaveFoam : register(t18);
SamplerState CoarseSampler : register(s1);
SamplerState ZoneSampler : register(s2);
SamplerState MirrorSampler : register(s3);
SamplerState NearRippleSampler : register(s4);
SamplerState FarRippleSampler : register(s8);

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

static const float kPi = 3.14159265;
static const float kGamma = 2.2;
static const float kWaterF0 = 0.02;
static const float kLeastVariance = 1.0e-8;
static const float kShallowWaves = 800.0;
static const float kMostTanh = 10.0;
static const float kCurrentWaveBoost = 20.0;
static const float kGlintRoughness = 0.03;
static const float kDiscAlpha = 0.02;
static const float kLeastAlpha = 1.0e-3;
static const float kLeastAcross = 1.0e-4;
static const float kLeastMasking = 1.0e-5;
static const float kGlintShoulder = 0.8;
static const float kZoneReflection = 0.5;
static const float kZoneRoughness = 0.1;
static const float kRefractionPerSlopeYard = 0.005;
static const float kMostRefractionYards = 50.0;
static const float kShoreYards = 0.5;
static const float kSunFadePerYard = 0.005;
static const float kColourMix = 0.5;
static const float kCoarseReach = 20.0;
static const float kMirrorReach = 128.0;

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

float EnvironmentShare(float roughness, float cosine)
{
    float4 r = roughness * float4(-1.0, -0.0275, -0.572, 0.022) + float4(1.0, 0.0425, 1.04, -0.04);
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

float3 Projected(float3 fromCamera)
{
    return fromCamera.x * client[13].xyw + fromCamera.y * client[14].xyw + fromCamera.z * client[15].xyw +
           client[16].xyw;
}

float3 Reflected(float3 fromCamera, float3 direction, float3 normal)
{
#if COARSE
    float facing = saturate((dot(direction, normal) + 1.0) * 0.45 + 0.1);
    float3 back = float3(-normal.xy, 0.0) - direction;
    float3 coarseClip = Projected(fromCamera + lerp(direction, back, facing) * kCoarseReach);
    float2 coarseUv = float2(coarseClip.x, -coarseClip.y) / coarseClip.z * 0.5 + 0.5;
    float3 colour = CoarseScene.Sample(CoarseSampler, coarseUv).rgb;
#else
    float3 colour = client[21].rgb;
#endif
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

Below Refracted(float2 uv, float2 slope, float surface, float straight)
{
    float2 bent = uv + slope * kRefractionPerSlopeYard * clamp(straight - surface, 0.0, kMostRefractionYards);
    float bentDepth = GroundDepth.SampleLevel(GroundSampler, bent, 0.0).x;
    bool blocked = bentDepth < surface;
    Below below;
    below.colour = Linear(SceneBelow.SampleLevel(SceneSampler, blocked ? uv : bent, 0.0).rgb);
    below.straightYards = max(straight - surface, 0.0);
    below.yards = blocked ? below.straightYards : max(bentDepth - surface, 0.0);
    return below;
}

float3 Scattered(WaterLook look, WaterLight light, float3 toCamera, float cosine, Waves waves, float distance,
                 float3 kept, float3 zoneColour)
{
    float g = look.anisotropy;
    float toward = -dot(toCamera, light.direction);
    float phase = (1.0 - g * g) / pow(max(1.0 + g * g - 2.0 * g * toward, 1.0e-6), 1.5);
    float forward = waves.tilt * (cosine * cosine * look.intensities.x + look.intensities.y);
    float bubbles = saturate(light.direction.z) * waves.oxygen * look.intensities.w / kPi;
    float normaliser = 1.0 / max(1.0, look.intensities.z + bubbles + forward);
    float3 sun = light.sun * kPi;
    float3 direct = (forward * phase / (4.0 * kPi) + bubbles) * normaliser * sun;
    float3 around = exp(-kSunFadePerYard * distance) / (4.0 * kPi) * sun + light.sky;
    float3 colour = lerp(lerp(look.trough, look.crest, kColourMix), zoneColour, light.zoneOwn);
    return (1.0 - kept) * (direct + lerp(look.intensities.z * around, 1.0, light.zoneOwn)) * colour;
}

float Glint(float variance, float smoothest, float3 normal, float3 toCamera, float3 toLight, float3 halfway)
{
    float upright = saturate(dot(normal, halfway));
    float lit = saturate(dot(normal, toLight));
    float seen = max(dot(normal, toCamera), kLeastMasking);
    float alpha = max(sqrt(smoothest * smoothest + variance), kLeastAlpha);
    float alongAlpha = saturate(alpha + kDiscAlpha);
    float acrossAlpha = saturate(alpha + waterGlint.w);
    float3 across = float3(-toCamera.y, toCamera.x, 0.0);
    across = length(across) > kLeastAcross ? across : float3(1.0, 0.0, 0.0);
    across = normalize(across - normal * dot(across, normal));
    float sideways = dot(halfway, across) / acrossAlpha;
    float lengthways = dot(halfway, cross(normal, across)) / alongAlpha;
    float lobe = sideways * sideways + lengthways * lengthways + upright * upright;
    float spread = alpha * alpha / (kPi * alongAlpha * acrossAlpha * alongAlpha * alongAlpha * lobe * lobe);
    float masking = 0.5 / max(lit * (seen * (1.0 - alpha) + alpha) + seen * (lit * (1.0 - alpha) + alpha),
                              kLeastMasking);
    return spread * masking * Fresnel(dot(toCamera, halfway)) * lit;
}

float3 Softened(float3 glint)
{
    float peak = max(max(glint.r, max(glint.g, glint.b)), 1.0e-6);
    return glint * (kGlintShoulder * (1.0 - exp(-peak / kGlintShoulder)) / peak);
}

float ShoreAlpha(float yards, float softness)
{
    float share = saturate(yards / (kShoreYards * (1.0 + softness)));
    return lerp(share, share * share * (3.0 - 2.0 * share), saturate(softness));
}

float4 main(RippledVertex vertex) : SV_Target
{
    float3 fromCamera = vertex.water.fromCamera;
    float distance = length(fromCamera);
    float3 direction = fromCamera / distance;
    float surface = ViewDepth(fromCamera);

    float2 uv = ScreenPlace(vertex.water.clip);
    float straight = GroundDepth.SampleLevel(GroundSampler, uv, 0.0).x;
    float column = max(straight - surface, 0.0) * max(-fromCamera.z, 0.0) / max(surface, 0.01);

    TypeMix types = TypesAt(client[17].xyz + fromCamera, client[23]);
    WaterLook look = LookOf(types);
    WaterLight light = LightOn(client[23], vertex.light);
    float2 place = client[17].xy + fromCamera.xy;
    float2 alongX = ddx(fromCamera.xy);
    float2 alongY = ddy(fromCamera.xy);
    Current current = CurrentAt(place, fromCamera.xy, client[23]);
    Waves waves = WavesAt(look, current, alongX, alongY, column);
    waves.rise += RippleRise(vertex);
    float3 normal = normalize(float3(vertex.water.normal.xy - waves.rise, vertex.water.normal.z));
    float3 calmer = normalize(float3(vertex.water.normal.xy - waves.rise * waterBody.w, vertex.water.normal.z));
    float cosine = clamp(-dot(direction, normal), 1.0e-3, 1.0);

    FoamPlace foamPlace = FoamPlaceAt(place, waves.rise, alongX, alongY, current);
    foamPlace.state = waves.foam;
    foamPlace.column = column;
    foamPlace.path = max(straight - surface, 0.0);
    foamPlace.softness = EdgeSoftness(client[23]);
    float4 foam = FoamAt(types, foamPlace);
    float3 foamColour = foam.rgb * FoamLight(client[23], vertex.light, normal, waves.foam);
    float roughness = saturate(pow(max(waves.variance, kLeastVariance), 0.25) +
                               lerp(look.roughness, kFoamRoughness, foam.a));

    Below below = Refracted(uv, waves.rise, surface, straight);
    float3 kept = exp(-look.absorption * below.yards);

    float2 stripPlace = vertex.water.depthColour + abs(waves.rise) * kZoneRoughness;
    float3 zoneColour = Linear(ZoneColours.Sample(ZoneSampler, stripPlace).rgb * vertex.light);
    float3 reflected = Reflected(fromCamera, direction, calmer);
    reflected = lerp(reflected, zoneColour, light.zoneOwn * kZoneReflection);

    float3 halfway = normalize(light.direction - direction);
    float leaves = 1.0 - Fresnel(-dot(direction, halfway)) * light.visible;
    float3 colour = lerp(kept * below.colour, foamColour, foam.a) * leaves;
    colour += Scattered(look, light, -direction, cosine, waves, surface, kept, zoneColour);
    colour += reflected * (EnvironmentShare(roughness, cosine) * look.reflection);
    float smoothest = lerp(kGlintRoughness, kFoamRoughness, foam.a);
    colour += Softened(light.glint * Glint(waves.variance, smoothest, normal, -direction, light.direction, halfway));

    float3 encoded = Encoded(KeepHue(colour));
    encoded = lerp(client[0].rgb, encoded, saturate(vertex.water.clientFog));
    return float4(encoded, ShoreAlpha(below.straightYards, foamPlace.softness));
}
