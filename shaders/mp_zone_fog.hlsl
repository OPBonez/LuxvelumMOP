#include "mp_fog_frame.hlsli"
#include "mp_fog_noise.hlsli"
#include "mp_fog_lamps.hlsli"
#include "mp_ray_frame.hlsli"
#include "mp_ray_character.hlsli"
#include "mp_light_shadow_frame.hlsli"

Texture2D<float4> SceneBeforeFog : register(t1);
Texture2D<float4> ShaftPicture : register(t5);
Texture2D<float4> NearerShadow : register(t6);
Texture2D<float4> FartherShadow : register(t7);

static const float kHorizonStart = 0.85;
static const float kHighlightKnee = 0.8;
static const float kLeastSurfaceRise = 0.02;
static const bool kLampsShine = LAMPS;
static const float kLeastNoisyLight = 1.0 / 32768.0;
static const float kCentreCoverage = 0.5;
static const float kNeighbourCoverage = 0.125;
static const float kHaloEdgeCosine = 0.5;
static const float kFewestSteps = 16.0;
static const float kStepsPerRootYard = 3.0;
static const float kSolidFog = 1.0 / 128.0;

struct ZoneLayer
{
    float start;
    float density;
    float g;
    float skyFalloff;
    float3 emissive;
    float strength;
    float3 diffuse;
    float exponent;
    float upperHeight;
    float upperFalloff;
    float lowerHeight;
    float lowerFalloff;
};

ZoneLayer LoadLayer(int index)
{
    int first = index * kRegistersPerLayer;
    ZoneLayer layer;
    layer.start = zoneLayers[first].x;
    layer.density = zoneLayers[first].y;
    layer.g = zoneLayers[first].z;
    layer.skyFalloff = zoneLayers[first].w;
    layer.emissive = zoneLayers[first + 1].rgb;
    layer.strength = zoneLayers[first + 1].w;
    layer.diffuse = zoneLayers[first + 2].rgb;
    layer.exponent = zoneLayers[first + 2].w;
    layer.upperHeight = zoneLayers[first + 3].x;
    layer.upperFalloff = zoneLayers[first + 3].y;
    layer.lowerHeight = zoneLayers[first + 3].z;
    layer.lowerFalloff = zoneLayers[first + 3].w;
    return layer;
}

int LayerCount()
{
    return (int)march.x;
}

float MaxDistance()
{
    return march.y;
}

float StepsFor(float travelled)
{
    return min(max(kStepsPerRootYard * sqrt(travelled), kFewestSteps), march.w);
}

float ClientGlow()
{
    return march.z;
}

float SurfaceAbove()
{
    return ground.z;
}

float Phase(float g, float cosine)
{
    float ratio = (1.0 - g) / sqrt(max(1.0 + g * g - 2.0 * g * cosine, 1.0e-6));
    return ratio * ratio * ratio;
}

float DistanceCurve(ZoneLayer layer, float distance)
{
    return 1.0 +
           layer.strength * pow(saturate(max(distance - layer.start, 0.0) / MaxDistance()) + 1.0e-6, layer.exponent);
}

float HeightProfile(ZoneLayer layer, float height)
{
    return saturate(exp((layer.upperHeight - height) * layer.upperFalloff)) *
           saturate(exp((height - layer.lowerHeight) * layer.lowerFalloff));
}

struct LightOnTheWay
{
    float4 nearer;
    float4 farther;
    float forwardShare;
    bool blocked;
};

LightOnTheWay LoadLight(float2 uv, float rayLength)
{
    float2 size = ceil(screen.xy / kShadowScale);
    float2 inside = clamp(uv * screen.xy / kShadowScale, 0.5, size - 0.5) / size;
    LightOnTheWay light;
    light.nearer = NearerShadow.SampleLevel(WrapSampler, inside, 0.0);
    light.farther = FartherShadow.SampleLevel(WrapSampler, inside, 0.0);
    light.forwardShare = 1.0 / rayLength;
    light.blocked = any(light.nearer + light.farther > 0.0);
    return light;
}

float BlockedAt(LightOnTheWay light, float distance)
{
    float slice = clamp(log2(max(distance * light.forwardShare, 1.0e-3) / kFirstSlice), 0.0, kLastSlice);
    return dot(light.nearer, saturate(1.0 - abs(slice - kNearerPlaces))) +
           dot(light.farther, saturate(1.0 - abs(slice - kFartherPlaces)));
}

float4 March(float3 glow[kMostLayers], float3 hiddenGlow[kMostLayers], float density[kMostLayers],
             LightOnTheWay light, float3 direction, float rise, float travelled, float steps, inout LampHaze haze)
{
    float brightest = 1.0;
    [unroll] for (int each = 0; each < kMostLayers; ++each)
    {
        brightest = max(brightest, 1.0 + max(glow[each].r, max(glow[each].g, glow[each].b)));
    }
    float3 radiance = 0.0;
    float transmittance = 1.0;
    bool solid = false;
    [loop] for (int step = 0; step < steps && !solid; ++step)
    {
        float from = step / steps;
        float to = min((step + 1) / steps, 1.0);
        float stepStart = travelled * from * from;
        float stepEnd = travelled * to * to;
        float3 stepRadiance = 0.0;
        float stepDepth = 0.0;
        float lampDepth = 0.0;
        float stepLength = stepEnd - stepStart;
        float3 position = cameraPosition.xyz + direction * (stepStart + stepLength * 0.5);
        float blocked = 0.0;
        [branch] if (light.blocked)
        {
            blocked = BlockedAt(light, stepStart + stepLength * 0.5);
        }
        float patchDensity = 1.0;
        bool patchesKnown = !PatchesShow(stepLength);
        [loop] for (int index = 0; index < LayerCount(); ++index)
        {
            ZoneLayer layer = LoadLayer(index);
            float begin = max(stepStart, layer.start);
            float length = max(stepEnd - begin, 0.0);
            float lampLength = kLampsShine ? max(stepEnd - max(stepStart, LampLayerStart(layer.start)), 0.0) : 0.0;
            float shown = length > 0.0 ? length : lampLength;
            [branch] if (shown > 0.0)
            {
                float middle = stepEnd - shown * 0.5;
                float perYard = density[index] * DistanceCurve(layer, middle) *
                                HeightProfile(layer, cameraPosition.z + rise * middle);
                float depth = perYard * shown;
                bool noiseShows = depth * transmittance * brightest > kLeastNoisyLight;
                [branch] if (noiseShows && !patchesKnown && BankPresence(index) < 1.0)
                {
                    patchDensity = PatchDensity(position, stepLength);
                    patchesKnown = true;
                }
                float bank = BankDensity(index, position, stepLength, noiseShows);
                perYard *= bank * lerp(patchDensity, 1.0, BankPresence(index));
                depth = perYard * length;
                lampDepth += perYard * lampLength;
                float3 scattered = lerp(glow[index], hiddenGlow[index], blocked);
                stepRadiance += (scattered + lerp(BankFade(index), layer.emissive, bank)) * depth;
                stepDepth += depth;
            }
        }
        float opacity = stepDepth < 1.0e-3 ? stepDepth * (1.0 - 0.5 * stepDepth) : 1.0 - exp(-stepDepth);
        radiance += transmittance * stepRadiance * (opacity / max(stepDepth, 1.0e-9));
        if (kLampsShine)
        {
            KeepHaze(haze, step, transmittance * sqrt(1.0 - opacity) * lampDepth / max(stepLength, 1.0e-6));
        }
        transmittance *= 1.0 - opacity;
        solid = transmittance * brightest < kSolidFog;
    }
    return solid ? float4(radiance / (1.0 - transmittance), 1.0) : float4(radiance, 1.0 - transmittance);
}

float3 RollOffHighlights(float3 colour, float3 knee)
{
    float3 span = max(1.0 - knee, 1.0e-4);
    return colour <= knee ? colour : knee + span * (1.0 - exp(-(colour - knee) / span));
}

float3 BeforeClientGlow(float3 onScreen, float glow)
{
    return 2.0 * onScreen / (1.0 + sqrt(1.0 + 4.0 * glow * onScreen));
}

float CoveredByTheCharacter(float2 pixel, float depth)
{
    float covered = ShareOfTheOwnCharacter(pixel, depth) * kCentreCoverage;
    [branch] if (KeepsTheCharacterApart() && all(pixel >= rayCharacterBox.xy) && all(pixel <= rayCharacterBox.zw))
    {
        static const float2 kNeighbours[4] = {{1.0, 0.0}, {-1.0, 0.0}, {0.0, 1.0}, {0.0, -1.0}};
        [unroll] for (int index = 0; index < 4; ++index)
        {
            float2 beside = clamp(pixel + kNeighbours[index], 0.5, screen.xy - 0.5);
            covered += ShareOfTheOwnCharacter(beside, DepthBuffer.Load(int3(int2(beside), 0))) * kNeighbourCoverage;
        }
    }
    return covered;
}

float3 AddShafts(float3 colour, float2 uv, float share, float glow)
{
    float3 shafts = ShaftPicture.SampleLevel(WrapSampler, uv, 0.0).rgb * rayColour.rgb * (ShaftStrength() * share);
    float3 onScreen = colour * (1.0 + glow * colour);
    onScreen += max(1.0 - onScreen, 0.0) * (1.0 - exp(-max(shafts, 0.0)));
    return BeforeClientGlow(onScreen, glow);
}

float4 main(Vertex vertex) : SV_Target
{
    float2 pixel = vertex.uv * screen.xy;
    int3 texel = int3(int2(pixel), 0);
    float depth = DepthBuffer.Load(texel);
    bool beyondFarClip = depth > screen.w;
    bool sky = IsSky(depth);

    float3 ray = RayAtUnitDepth(vertex.uv);
    float rayLength = length(ray);
    float3 direction = ray / rayLength;
    float forward = ForwardDistance(depth);
    float horizonBlend = beyondFarClip ? 1.0 : smoothstep(ground.y * kHorizonStart, ground.y, forward);
    float travelled = min(lerp(forward, MaxDistance(), horizonBlend) * rayLength, MaxDistance());
    [flatten] if (SurfaceAbove() > 0.0 && direction.z > kLeastSurfaceRise)
    {
        travelled = min(travelled, SurfaceAbove() / direction.z);
    }
    float upward = sky ? abs(direction.z) : max(direction.z, 0.0);
    float rise = lerp(direction.z, upward, horizonBlend);
    float cosine = clamp(dot(direction, lightDirection.xyz), -1.0, 1.0);

    float3 glow[kMostLayers];
    float3 hiddenGlow[kMostLayers];
    float density[kMostLayers];
    [unroll] for (int index = 0; index < kMostLayers; ++index)
    {
        ZoneLayer layer = LoadLayer(index);
        float phase = Phase(layer.g, cosine);
        glow[index] = layer.diffuse * phase;
        hiddenGlow[index] = layer.diffuse * min(phase, Phase(layer.g, kHaloEdgeCosine));
        density[index] = layer.density * (sky ? exp(-upward * layer.skyFalloff) : 1.0);
    }

    travelled = max(travelled, 1.0e-3);
    float steps = StepsFor(travelled);
    LampHaze haze = NoHaze(travelled, steps);
    float4 fog = March(glow, hiddenGlow, density, LoadLight(vertex.uv, rayLength), direction, rise, travelled, steps,
                       haze);
    if (kLampsShine)
    {
        fog.rgb += LampGlow(haze, direction, travelled);
    }
    float3 scene = pow(abs(SceneBeforeFog.Load(texel).rgb), 2.2);
    float3 lit = RollOffHighlights(scene * (1.0 - fog.a) + fog.rgb, max(kHighlightKnee, scene));
    float3 colour = pow(max(lit, 0.0), 1.0 / 2.2);
    colour = lerp(colour, BeforeClientGlow(colour, ClientGlow()), fog.a);
#if SHAFTS
    [branch] if (ShaftStrength() > 0.0)
    {
        colour = AddShafts(colour, vertex.uv, 1.0 - CoveredByTheCharacter(pixel, depth), ClientGlow());
    }
#endif
    return float4(colour + Dither(pixel) / 255.0, 1.0);
}
