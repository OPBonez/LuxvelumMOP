#include "zone_fog.h"

#include "../fog_data.h"
#include "../log.h"
#include "../zone_halo.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace mop
{
namespace
{
constexpr float kClassicUnits = 0.01f;
constexpr float kMaxDistance = 5000.0f;
constexpr float kFogRangeMargin = 300.0f;
constexpr float kDefaultGroundFog = 0.6f;
constexpr int kHazeLayer = 0;
constexpr int kFarLayer = 1;
constexpr float kMostG = 0.99f;
constexpr float kLeastLampDensity = 0.05f;
constexpr float kDensestFullGlow = 0.0075f;
constexpr float kLampClearance = 50.0f;
constexpr float kMostNormalisedG = 0.95f;
constexpr float kFourPi = 12.5663706f;
constexpr float kSunRises = 0.2013889f;
constexpr float kSunSets = 0.9236111f;
constexpr float kWaterIndexOfRefraction = 1.333f;
constexpr float kWaterF0 = 0.02f;
constexpr float kLightHalfWidth = 0.02f;
constexpr float kReferenceBelowCamera = 1.0f;
constexpr float kClearSkyReferenceUpward = 0.005f;
constexpr float kMostClearSky = 0.9999f;
constexpr float kLeastHueLuminance = 1.0e-4f;
constexpr float kNoiseCurveMean = 0.5f;
constexpr float kLeastDirectLuminance = 1.0e-3f;
constexpr float kLeastLightMatch = 0.75f;
constexpr float kLuminanceWeights[3] = {0.2126f, 0.7152f, 0.0722f};
constexpr int kOutlandMap = 530;
constexpr int kNorthrendMap = 571;
constexpr float kOutlandLeastY = -2550.0f;
constexpr int kGoblinMap = 648;
constexpr float kKezanMostX = -4000.0f;
constexpr uint32_t kFirstCataclysmLight = 3000000;
constexpr uint32_t kFirstPandariaLight = 4000000;
constexpr ULONGLONG kLogSpacingMs = 10000;
constexpr int kOpacitySteps = 16;
constexpr int kDeepWaterSteps = 64;
constexpr double kLongestDriftStep = 0.25;
constexpr float kPatchTexels = 32.0f;
constexpr float kLeastPatchScale = 0.001f;
constexpr float kShaftsBelowHorizon = -0.03f;
constexpr float kShaftsFullHeight = 0.10f;
constexpr float kMoonShafts = 0.35f;
constexpr float kMostShafts = 8.0f;
constexpr float kLeastHuePeak = 1.0e-4f;

struct Region
{
    const char* name;
    float density;
    float skyColour;
    float lamps;
};

struct BankDrift
{
    double phase[2][3];
    double inverseTile[2];
};

ZoneFogSettings g_settings;
BankDrift g_drift[kMostZoneLayers] = {};
double g_driftSeconds = -1.0;
ULONGLONG g_nextLog = 0;
int g_loggedMap = -2;
int g_loggedZone = -2;

float SmoothStep(float from, float to, float x)
{
    const float t = std::clamp((x - from) / (to - from), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

float Luminance(const float* rgb)
{
    return rgb[0] * kLuminanceWeights[0] + rgb[1] * kLuminanceWeights[1] + rgb[2] * kLuminanceWeights[2];
}

void LinearLight(const float* display, float scale, float* linear)
{
    for (int channel = 0; channel < 3; ++channel)
    {
        linear[channel] = std::pow(std::max(display[channel] * scale, 0.0f), 2.2f);
    }
}

void Mix(float* towards, const float* other, float share)
{
    for (int channel = 0; channel < 3; ++channel)
    {
        towards[channel] += (other[channel] - towards[channel]) * share;
    }
}

Region RegionAt(int mapId, const float* camera)
{
    if (mapId == kNorthrendMap)
    {
        return {"Northrend", g_settings.northrendDensity, g_settings.northrendSkyColour, g_settings.northrendLamps};
    }
    if (mapId == kOutlandMap)
    {
        return camera[1] < kOutlandLeastY
                   ? Region{"starting zones", g_settings.startingZoneDensity, g_settings.startingZoneSkyColour,
                            g_settings.startingZoneLamps}
                   : Region{"Outland", g_settings.outlandDensity, g_settings.outlandSkyColour,
                            g_settings.outlandLamps};
    }
    return {"Azeroth", g_settings.azerothDensity, g_settings.azerothSkyColour, g_settings.azerothLamps};
}

Region TowardsRegion(const Region& from, const Region& to, float share)
{
    const auto mixed = [share](float a, float b) { return a + (b - a) * share; };
    return {share >= 0.5f ? to.name : from.name, mixed(from.density, to.density),
            mixed(from.skyColour, to.skyColour), mixed(from.lamps, to.lamps)};
}

Region RegionOf(const AuthoredFog& authored, int mapId, const float* camera)
{
    float cataclysm = 0.0f;
    float pandaria = 0.0f;
    for (int index = 0; index < authored.lightCount; ++index)
    {
        const uint32_t light = authored.lightIds[index];
        const float weight = authored.lightWeights[index];
        cataclysm += light >= kFirstCataclysmLight && light < kFirstPandariaLight ? weight : 0.0f;
        pandaria += light >= kFirstPandariaLight ? weight : 0.0f;
    }
    const Region base = RegionAt(mapId, camera);
    if (pandaria > 0.0f)
    {
        return TowardsRegion(base, {"Pandaria", g_settings.pandariaDensity, g_settings.pandariaSkyColour,
                                    g_settings.pandariaLamps}, std::min(pandaria, 1.0f));
    }
    const bool kezan = mapId == kGoblinMap && camera[0] < kKezanMostX;
    return TowardsRegion(base, {kezan ? "Kezan" : "Cataclysm",
                                kezan ? g_settings.kezanDensity : g_settings.cataclysmDensity,
                                g_settings.cataclysmSkyColour, g_settings.cataclysmLamps}, std::min(cataclysm, 1.0f));
}

float LayerSetting(int layer)
{
    switch (layer)
    {
    case kHazeLayer:
        return g_settings.haze;
    case kFarLayer:
        return g_settings.farFog;
    default:
        return g_settings.groundFog / kDefaultGroundFog;
    }
}

float NormalisedPhaseScale(float g)
{
    const float capped = std::min(g, kMostNormalisedG);
    return (1.0f + capped) / (kFourPi * (1.0f - capped) * (1.0f - capped));
}

float NoisePresence(const AuthoredNoise& noise)
{
    return noise.octaveShare[0] + noise.octaveShare[1] > 0.0f ? std::clamp(noise.presence, 0.0f, 1.0f) : 0.0f;
}

void AdvanceDrift(const AuthoredFog& authored, const float* camera, double seconds)
{
    const double elapsed = g_driftSeconds < 0.0 ? 0.0 : std::clamp(seconds - g_driftSeconds, 0.0, kLongestDriftStep);
    g_driftSeconds = seconds;
    for (int layer = 0; layer < kMostZoneLayers; ++layer)
    {
        const AuthoredNoise& noise = authored.layers[layer].noise;
        for (int octave = 0; octave < 2; ++octave)
        {
            const bool drawn = layer < authored.layerCount && noise.tileYards[octave] > 0.0f;
            const double inverseTile = drawn ? 1.0 / noise.tileYards[octave] : 0.0;
            for (int axis = 0; axis < 3; ++axis)
            {
                double& phase = g_drift[layer].phase[octave][axis];
                phase += camera[axis] * (inverseTile - g_drift[layer].inverseTile[octave]) +
                         noise.velocity[octave][axis] * inverseTile * elapsed;
                phase -= std::floor(phase);
            }
            g_drift[layer].inverseTile[octave] = inverseTile;
        }
    }
}

LayerBanks BanksFrom(const AuthoredNoise& noise, const BankDrift& drift, float ambient)
{
    LayerBanks banks = {};
    banks.presence = NoisePresence(noise);
    if (banks.presence <= 0.0f)
    {
        return banks;
    }
    LinearLight(noise.fade, ambient, banks.fade);
    const float shares = noise.octaveShare[0] + noise.octaveShare[1];
    for (int octave = 0; octave < 2; ++octave)
    {
        if (drift.inverseTile[octave] <= 0.0)
        {
            continue;
        }
        for (int axis = 0; axis < 3; ++axis)
        {
            banks.octaves[octave][axis] = static_cast<float>(drift.phase[octave][axis] / drift.inverseTile[octave]);
        }
        banks.octaves[octave][3] = static_cast<float>(drift.inverseTile[octave]);
        banks.weights[octave] = noise.octaveShare[octave] / shares;
    }
    return banks;
}

float MeanDensity(const LayerBanks& banks)
{
    return 1.0f - banks.presence * (1.0f - kNoiseCurveMean);
}

void PatchesAt(double seconds, float* patches)
{
    const float scale = std::max(g_settings.patchScale, kLeastPatchScale);
    patches[0] = std::clamp(g_settings.patchAmount, 0.0f, 1.0f);
    patches[1] = scale;
    patches[2] = static_cast<float>(std::fmod(seconds * g_settings.patchWind, kPatchTexels / scale));
    patches[3] = 0.0f;
}

void ApplyMeanNoise(const AuthoredNoise& noise, float ambient, ZoneLayer& layer)
{
    const float presence = NoisePresence(noise);
    if (presence <= 0.0f)
    {
        return;
    }
    const float thinned = (1.0f - kNoiseCurveMean) * (1.0f - presence);
    const float total = kNoiseCurveMean + thinned;
    float fade[3];
    LinearLight(noise.fade, ambient, fade);
    Mix(layer.emissive, fade, presence * thinned / total);
    layer.density *= 1.0f - presence * (1.0f - kNoiseCurveMean);
}

void TakeClientHue(const float* clientFog, float share, float* emissive)
{
    const float hueLuminance = Luminance(clientFog);
    if (share <= 0.0f || hueLuminance <= kLeastHueLuminance)
    {
        return;
    }
    const float brightness = Luminance(emissive) / hueLuminance;
    const float wanted[3] = {clientFog[0] * brightness, clientFog[1] * brightness, clientFog[2] * brightness};
    Mix(emissive, wanted, share);
}

float LightMatch(const AuthoredFog& authored, const SkyState* sky)
{
    if (!sky || !authored.hasClassicDirectLight)
    {
        return 1.0f;
    }
    float classic[3];
    float direct[3];
    float ambient[3];
    LinearLight(authored.classicDirectLight, 1.0f, classic);
    LinearLight(sky->directLight, 1.0f, direct);
    LinearLight(sky->ambientLight, 1.0f, ambient);
    const float wanted = Luminance(classic);
    return wanted < kLeastDirectLuminance
               ? 1.0f
               : std::clamp((Luminance(direct) + Luminance(ambient)) / wanted, kLeastLightMatch, 1.0f);
}

ZoneLayer LayerFrom(const AuthoredLayer& authored, float density, float scatter, bool night,
                    float lightAboveHorizon, float referenceHeight, const float* clientFog, float skyShare,
                    bool meanNoise)
{
    ZoneLayer layer = {};
    const float shadow = authored.shadowed * (1.0f - lightAboveHorizon);
    const float heightBase = authored.relativeHeights * referenceHeight;
    layer.start = std::clamp(authored.start, 0.0f, kMaxDistance - kFogRangeMargin);
    layer.density = authored.density * kClassicUnits * density *
                    (1.0f + (authored.shadowMultiplier - 1.0f) * shadow);
    layer.g = std::clamp(authored.g, -kMostG, kMostG);
    layer.strength = authored.strength;
    layer.exponent = authored.exponent > 0.0f ? authored.exponent : 1.0f;
    layer.upperHeight = authored.upperHeight + heightBase;
    layer.upperFalloff = std::max(authored.upperDensity, 0.0f) * kClassicUnits;
    layer.lowerHeight = authored.lowerHeight + heightBase;
    layer.lowerFalloff = std::max(authored.lowerDensity, 0.0f) * kClassicUnits;
    layer.skyFalloff = authored.clearSky > 0.0f ? -std::log(1.0f - std::min(authored.clearSky, kMostClearSky)) /
                                                      kClearSkyReferenceUpward
                                                : 0.0f;

    float shadowEmissive[3];
    LinearLight(authored.emissive, g_settings.ambient, layer.emissive);
    LinearLight(authored.shadowEmissive, g_settings.ambient, shadowEmissive);
    TakeClientHue(clientFog, skyShare, layer.emissive);
    TakeClientHue(clientFog, skyShare, shadowEmissive);
    Mix(layer.emissive, shadowEmissive, shadow);
    if (meanNoise)
    {
        ApplyMeanNoise(authored.noise, g_settings.ambient, layer);
    }

    const float sunless = std::min(authored.sunless + (night ? 0.0f : authored.sunlessByDay), 1.0f);
    LinearLight(authored.diffuse, 1.0f - sunless, layer.diffuse);
    const float light = authored.intensity * scatter * NormalisedPhaseScale(layer.g) * (1.0f - shadow);
    for (float& channel : layer.diffuse)
    {
        channel *= light;
    }
    return layer;
}

ShaftLight ShaftsFrom(const AuthoredFog& authored, const SkyState& sky, float height)
{
    ShaftLight light;
    const float sunless = std::min(authored.sunless + (sky.night ? 0.0f : authored.sunlessByDay), 1.0f);
    light.strength = std::clamp(g_settings.shafts, 0.0f, kMostShafts) *
                     SmoothStep(kShaftsBelowHorizon, kShaftsFullHeight, height) *
                     (sky.night ? kMoonShafts : 1.0f) * (1.0f - sunless) * (1.0f - sky.indoors) * (1.0f - sky.storm);
    const float* hue = sky.directLight;
    float mostForward = -2.0f;
    for (int index = 0; index < authored.layerCount; ++index)
    {
        const AuthoredLayer& layer = authored.layers[index];
        const float peak = std::max(layer.diffuse[0], std::max(layer.diffuse[1], layer.diffuse[2]));
        if (layer.g > mostForward && peak > kLeastHuePeak)
        {
            mostForward = layer.g;
            hue = layer.diffuse;
        }
    }
    const float peak = std::max(std::max(hue[0], std::max(hue[1], hue[2])), kLeastHuePeak);
    for (int channel = 0; channel < 3; ++channel)
    {
        light.colour[channel] = hue[channel] / peak;
    }
    return light;
}

float ReferenceHeight(float cameraHeight, float cameraRise)
{
    return std::min(cameraHeight, cameraHeight + cameraRise) - kReferenceBelowCamera;
}

float ShareEnteringWater(float lightRise, float storm)
{
    const float rise = std::clamp(lightRise, 0.0f, 1.0f);
    const float rate = rise + (1.0f - rise) * std::clamp(storm, 0.0f, 1.0f);
    return (1.0f - kWaterF0) * (1.0f - std::pow(1.0f - rate, 5.0f));
}

float WaterScatter(const AuthoredFog& authored, const SkyState* sky, float lightRise, float indoors)
{
    return std::max(g_settings.underwaterSun, 0.0f) * ShareEnteringWater(lightRise, sky ? sky->storm : 0.0f) *
           LightMatch(authored, sky) * (1.0f - indoors);
}

ZoneLayer InWater(ZoneLayer layer)
{
    layer.skyFalloff = 0.0f;
    for (int channel = 0; channel < 3; ++channel)
    {
        layer.emissive[channel] *= std::max(g_settings.underwaterBrightness, 0.0f);
        layer.diffuse[channel] *= std::max(g_settings.underwaterBrightness, 0.0f);
    }
    return layer;
}

float HeightShare(const ZoneLayer& layer, float height)
{
    return std::min(std::exp((layer.upperHeight - height) * layer.upperFalloff), 1.0f) *
           std::min(std::exp((height - layer.lowerHeight) * layer.lowerFalloff), 1.0f);
}

float LevelDepth(const ZoneLayer& layer, float height, float from, float to, float maxDistance)
{
    const float begin = std::max(from, layer.start);
    const float length = to - begin;
    if (length <= 0.0f)
    {
        return 0.0f;
    }
    const float travelled = std::clamp((begin + length * 0.5f - layer.start) / maxDistance, 0.0f, 1.0f);
    return layer.density * length * HeightShare(layer, height) *
           (1.0f + layer.strength * std::pow(travelled, layer.exponent));
}

float LevelOpacity(const ZoneFog& fog, float height, float distance)
{
    float opticalDepth = 0.0f;
    for (int index = 0; index < fog.layerCount; ++index)
    {
        const ZoneLayer& layer = fog.layers[index];
        for (int step = 0; step < kOpacitySteps; ++step)
        {
            const float from = static_cast<float>(step) / kOpacitySteps;
            const float to = static_cast<float>(step + 1) / kOpacitySteps;
            opticalDepth += MeanDensity(fog.banks[index]) * LevelDepth(layer, height, distance * from * from,
                                                                       distance * to * to, fog.maxDistance);
        }
    }
    return 1.0f - std::exp(-opticalDepth);
}

float LampShareInThickFog(const ZoneFog& fog, float height)
{
    float perYard = 0.0f;
    for (int index = 0; index < fog.layerCount; ++index)
    {
        const ZoneLayer& layer = fog.layers[index];
        if (layer.start < kLampClearance)
        {
            perYard += layer.density * MeanDensity(fog.banks[index]) * HeightShare(layer, height);
        }
    }
    return kDensestFullGlow / std::max(perYard, kDensestFullGlow);
}

LightParamsSelection SelectionFor(const SkyState* sky)
{
    LightParamsSelection selection;
    if (sky)
    {
        selection.stormBlend = sky->storm;
        selection.underWater = sky->liquid == CameraLiquid::Water;
    }
    return selection;
}

std::string LightNames(const AuthoredFog& authored)
{
    std::string names;
    for (int index = 0; index < authored.lightCount; ++index)
    {
        char one[32];
        std::snprintf(one, sizeof(one), " %u:%.2f", authored.lightIds[index], authored.lightWeights[index]);
        names += one;
    }
    return names;
}

void Report(const WorldState& world, const SkyState* sky, const FrameInputs& inputs, const Region& region, const AuthoredFog& authored,
            const ZoneHalo& halo, bool found, const ZoneFog& fog)
{
    const ULONGLONG now = GetTickCount64();
    const bool moved = world.mapId != g_loggedMap || world.zoneId != g_loggedZone;
    if (!moved && now < g_nextLog)
    {
        return;
    }
    g_nextLog = now + kLogSpacingMs;
    g_loggedMap = world.mapId;
    g_loggedZone = world.zoneId;
    VF_LOG_INFO("mop: map %d (%s) zone %d at %.0f %.0f %.0f, clock %02d:%02d day %.4f, %s; lights%s", world.mapId,
                region.name, world.zoneId, inputs.camera[0], inputs.camera[1], inputs.camera[2], world.hour,
                world.minute, world.dayFraction, found ? "zone fog" : "no zone fog here, the simple fog draws",
                LightNames(authored).c_str());
    if (sky)
    {
        VF_LOG_INFO("mop:   sky: storm %.2f, %s drawn at %.3f %.3f %.3f; indoors %.2f, fog kept %.2f", sky->storm,
                    sky->night ? "moon" : "sun", sky->toBody[0], sky->toBody[1], sky->toBody[2], sky->indoors,
                    IndoorDensityScale(sky->indoors));
        if (sky->liquid != CameraLiquid::None)
        {
            VF_LOG_INFO("mop:   in liquid %d, %s, its surface %.2f yd above the camera", sky->liquidType,
                        sky->liquid == CameraLiquid::Water ? "water" : "lava or slime", sky->surfaceAbove);
        }
        VF_LOG_INFO("mop:   direct light %.2f %.2f %.2f and ambient %.2f %.2f %.2f against direct %.2f %.2f %.2f in the "
                    "fog data, match %.2f; client glow %.2f, allowed for %.2f",
                    sky->directLight[0], sky->directLight[1], sky->directLight[2], sky->ambientLight[0],
                    sky->ambientLight[1], sky->ambientLight[2], authored.classicDirectLight[0],
                    authored.classicDirectLight[1], authored.classicDirectLight[2], LightMatch(authored, sky),
                    sky->glow, fog.glow);
    }
    else
    {
        VF_LOG_INFO("mop:   the sky could not be read, clear weather and the shading light stand in");
    }
    if (!found)
    {
        return;
    }
    VF_LOG_INFO("mop:   factors here: sun %.2f moon %.2f density %.2f; to the light %.2f %.2f %.2f; client fog colour "
                "%.3f %.3f %.3f; opacity 10/25/50/100/500 yd %.2f %.2f %.2f %.2f %.2f",
                halo.sun, halo.moon, halo.density, inputs.lightDirection[0], inputs.lightDirection[1],
                inputs.lightDirection[2], inputs.nearFogColour[0], inputs.nearFogColour[1], inputs.nearFogColour[2],
                LevelOpacity(fog, inputs.camera[2], 10.0f), LevelOpacity(fog, inputs.camera[2], 25.0f),
                LevelOpacity(fog, inputs.camera[2], 50.0f), LevelOpacity(fog, inputs.camera[2], 100.0f),
                LevelOpacity(fog, inputs.camera[2], 500.0f));
    for (int index = 0; index < fog.layerCount; ++index)
    {
        const ZoneLayer& layer = fog.layers[index];
        VF_LOG_INFO("mop:   layer %d: start %.0f density %.6f curve %.2f^%.2f g %.2f diffuse %.2f %.2f %.2f emissive "
                    "%.2f %.2f %.2f upper %.1f/%.4f lower %.1f/%.4f",
                    index, layer.start, layer.density, layer.strength, layer.exponent, layer.g, layer.diffuse[0],
                    layer.diffuse[1], layer.diffuse[2], layer.emissive[0], layer.emissive[1], layer.emissive[2],
                    layer.upperHeight, layer.upperFalloff, layer.lowerHeight, layer.lowerFalloff);
        const LayerBanks& banks = fog.banks[index];
        if (banks.presence > 0.0f)
        {
            VF_LOG_INFO("mop:   layer %d drifts in banks: presence %.2f, tiles %.0f/%.0f yd, offsets %.1f %.1f %.1f and "
                        "%.1f %.1f %.1f",
                        index, banks.presence, 1.0f / std::max(banks.octaves[0][3], 1.0e-6f),
                        1.0f / std::max(banks.octaves[1][3], 1.0e-6f), banks.octaves[0][0], banks.octaves[0][1],
                        banks.octaves[0][2], banks.octaves[1][0], banks.octaves[1][1], banks.octaves[1][2]);
        }
    }
}
}

void ConfigureZoneFog(const ZoneFogSettings& settings, const std::string& dataPath, const std::string& shippedZones,
                      const std::string& ownZones)
{
    g_settings = settings;
    if (!g_settings.enabled)
    {
        VF_LOG_INFO("mop: zone fog off, the simple fog draws everywhere");
        return;
    }
    g_settings.enabled = GlobalFogData().Load(dataPath);
    GlobalZoneHalo().Load(shippedZones, ownZones);
    VF_LOG_INFO("mop: zone fog %s from %s", g_settings.enabled ? "loaded" : "NOT loaded", dataPath.c_str());
}

void UpdateZoneFog(const ZoneFogSettings& settings)
{
    const bool loaded = g_settings.enabled;
    g_settings = settings;
    g_settings.enabled = loaded;
}

bool UnderwaterFogOn()
{
    return g_settings.underwater;
}

bool UnderwaterBlurKept()
{
    return g_settings.underwaterBlur;
}

void BendIntoWater(float storm, float* direction)
{
    const float level = (1.0f - std::clamp(storm, 0.0f, 1.0f)) / kWaterIndexOfRefraction;
    direction[0] *= level;
    direction[1] *= level;
    direction[2] = std::sqrt(std::max(1.0f - direction[0] * direction[0] - direction[1] * direction[1], 0.0f));
}

bool InteriorAware()
{
    return g_settings.interiorAware;
}

float IndoorDensityScale(float indoors)
{
    return 1.0f + (std::clamp(g_settings.interiorDensity, 0.0f, 1.0f) - 1.0f) * indoors;
}

bool BuildZoneFog(WorldState world, const FrameInputs& inputs, const ZoneFogMoment& moment, ZoneFog& fog)
{
    fog = {};
    const SkyState* sky = moment.sky;
    const LightParamsSelection selection = SelectionFor(sky);
    world.dayFraction = sky ? sky->dayFraction : world.dayFraction;
    const bool inWater = selection.underWater;
    AuthoredFog authored = {};
    const bool found =
        GlobalFogData().Resolve(world.mapId, inputs.camera, world.dayFraction, selection, authored) &&
        (!inWater || authored.layerCount > 0);
    const Region region = RegionOf(authored, world.mapId, inputs.camera);
    const ZoneHalo halo =
        GlobalZoneHalo().Advance(world.zoneId, "", static_cast<double>(GetTickCount64()) / 1000.0);
    fog.maxDistance = std::max(kMaxDistance, moment.farClip);
    fog.glow = sky && moment.glowFollows && g_settings.glowCompensation ? sky->glow : 0.0f;
    if (moment.noiseReady && !inWater)
    {
        PatchesAt(moment.seconds, fog.patches);
    }
    if (found)
    {
        const bool banks = g_settings.banks && moment.noiseReady && !inWater;
        if (g_settings.lamps && !inWater)
        {
            fog.lamps.intensity = std::max(g_settings.lampIntensity, 0.0f);
            fog.lamps.reach = std::max(region.lamps, 0.0f);
            fog.lamps.gain = fog.lamps.reach / std::max(region.density, kLeastLampDensity);
            fog.lamps.phase = g_settings.lampPhase;
        }
        if (!inWater)
        {
            AdvanceDrift(authored, inputs.camera, moment.seconds);
        }
        if (sky && !inWater)
        {
            fog.shafts = ShaftsFrom(authored, *sky, inputs.lightDirection[2]);
        }
        const bool night = sky ? sky->night : world.dayFraction < kSunRises || world.dayFraction > kSunSets;
        const float indoors = sky ? sky->indoors : 0.0f;
        const float airScatter = night ? g_settings.moonScatter * halo.moon : g_settings.sunScatter * halo.sun;
        const float scatter = inWater ? WaterScatter(authored, sky, inputs.lightDirection[2], indoors)
                                      : airScatter * LightMatch(authored, sky) * (1.0f - indoors);
        const float airDensity = g_settings.density * region.density * halo.density * IndoorDensityScale(indoors);
        const float clientHue = inWater ? 0.0f : std::clamp(region.skyColour, 0.0f, 1.0f);
        const float aboveHorizon = SmoothStep(-kLightHalfWidth, kLightHalfWidth, inputs.lightDirection[2]);
        const float reference = ReferenceHeight(inputs.camera[2], inputs.view[2][2]);
        float clientFog[3];
        LinearLight(moment.clientFogColour, 1.0f, clientFog);
        for (int index = 0; index < std::min(authored.layerCount, kMostZoneLayers); ++index)
        {
            const float density =
                inWater ? std::max(g_settings.underwaterDensity, 0.0f) : airDensity * LayerSetting(index);
            const ZoneLayer drawn = LayerFrom(authored.layers[index], density, scatter, night, aboveHorizon, reference,
                                              clientFog, clientHue, g_settings.banks && !banks);
            const ZoneLayer layer = inWater ? InWater(drawn) : drawn;
            if (layer.density > 0.0f)
            {
                if (banks)
                {
                    fog.banks[fog.layerCount] =
                        BanksFrom(authored.layers[index].noise, g_drift[index], g_settings.ambient);
                }
                fog.layers[fog.layerCount++] = layer;
            }
        }
    }
    fog.lamps.gain *= LampShareInThickFog(fog, inputs.camera[2]);
    Report(world, sky, inputs, region, authored, halo, found, fog);
    return found;
}

bool ResolveZoneFog(const FrameInputs& inputs, const ZoneFogMoment& moment, ZoneFog& fog)
{
    fog = {};
    WorldState world;
    return g_settings.enabled && ReadWorldState(world) && BuildZoneFog(world, inputs, moment, fog);
}

bool ResolveWaterGlow(SkyState sky, const float* camera, const float* direction, bool glowFollows, WaterGlow& glow)
{
    glow = {};
    WorldState world;
    if (!g_settings.enabled || !g_settings.underwater || sky.liquid != CameraLiquid::Water || !ReadWorldState(world))
    {
        return false;
    }
    AuthoredFog authored = {};
    if (!GlobalFogData().Resolve(world.mapId, camera, sky.dayFraction, SelectionFor(&sky), authored) ||
        authored.layerCount <= 0)
    {
        return false;
    }
    const float indoors = InteriorAware() ? sky.indoors : 0.0f;
    const float scatter = WaterScatter(authored, &sky, sky.toBody[2], indoors);
    const float aboveHorizon = SmoothStep(-kLightHalfWidth, kLightHalfWidth, sky.toBody[2]);
    const float reference = ReferenceHeight(camera[2], direction[2]);
    const float clientFog[3] = {};
    const int count = std::min(authored.layerCount, kMostZoneLayers);
    ZoneLayer layers[kMostZoneLayers] = {};
    for (int index = 0; index < count; ++index)
    {
        layers[index] = InWater(LayerFrom(authored.layers[index], std::max(g_settings.underwaterDensity, 0.0f), scatter,
                                          sky.night, aboveHorizon, reference, clientFog, 0.0f, g_settings.banks));
    }
    float seen[kMostZoneLayers] = {};
    float transmittance = 1.0f;
    for (int step = 0; step < kDeepWaterSteps; ++step)
    {
        const float from = static_cast<float>(step) / kDeepWaterSteps;
        const float to = static_cast<float>(step + 1) / kDeepWaterSteps;
        float depths[kMostZoneLayers] = {};
        float depth = 0.0f;
        for (int index = 0; index < count; ++index)
        {
            depths[index] = LevelDepth(layers[index], camera[2], kMaxDistance * from * from, kMaxDistance * to * to,
                                       kMaxDistance);
            depth += depths[index];
        }
        const float opacity = 1.0f - std::exp(-depth);
        for (int index = 0; index < count && depth > 0.0f; ++index)
        {
            seen[index] += transmittance * opacity * depths[index] / depth;
        }
        transmittance *= 1.0f - opacity;
    }
    for (int index = 0; index < count; ++index)
    {
        for (int channel = 0; channel < 3; ++channel)
        {
            glow.own[index][channel] = layers[index].emissive[channel] * seen[index];
            glow.sunlit[index][channel] = layers[index].diffuse[channel] * seen[index];
        }
        glow.own[index][3] = layers[index].g;
    }
    std::copy(sky.toBody, sky.toBody + 3, glow.light);
    BendIntoWater(sky.storm, glow.light);
    glow.light[3] = glowFollows && g_settings.glowCompensation ? sky.glow : 0.0f;
    return true;
}

bool ResolveZoneGrading(ZoneGrading& grading)
{
    WorldState world;
    SkyState sky;
    float camera[3];
    float direction[3];
    if (!g_settings.enabled || !ReadWorldState(world) || !ReadSkyState(sky) || !ReadClientCamera(camera, direction))
    {
        return false;
    }
    if (!g_settings.underwater)
    {
        sky.liquid = CameraLiquid::None;
    }
    AuthoredFog authored = {};
    GlobalFogData().Resolve(world.mapId, camera, sky.dayFraction, SelectionFor(&sky), authored);
    const float covered = (authored.coverage - kMinimumClassicCoverage) / (1.0f - kMinimumClassicCoverage);
    grading.weight = authored.hasGradingCurve ? std::clamp(covered, 0.0f, 1.0f) : 0.0f;
    std::memcpy(grading.curve, authored.gradingCurve, sizeof(grading.curve));
    return true;
}
}
