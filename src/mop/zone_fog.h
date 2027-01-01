#pragma once

#include "frame_inputs.h"
#include "sun_shafts.h"
#include "world_lamps.h"
#include "world_state.h"
#include "../fog_data.h"

#include <string>

namespace mop
{
constexpr int kMostZoneLayers = 3;

struct ZoneFogSettings
{
    bool enabled = true;
    bool glowCompensation = true;
    bool banks = false;
    bool interiorAware = true;
    float interiorDensity = 0.15f;
    bool underwater = true;
    bool underwaterBlur = false;
    float underwaterDensity = 1.0f;
    float underwaterBrightness = 1.0f;
    float underwaterSun = 1.0f;
    float patchAmount = 0.15f;
    float patchScale = 0.025f;
    float patchWind = 0.5f;
    float density = 1.0f;
    float haze = 1.0f;
    float groundFog = 0.6f;
    float farFog = 1.0f;
    float ambient = 1.0f;
    float sunScatter = 1.0f;
    float moonScatter = 0.2f;
    float azerothDensity = 1.0f;
    float outlandDensity = 0.15f;
    float northrendDensity = 0.15f;
    float startingZoneDensity = 1.0f;
    float cataclysmDensity = 0.7f;
    float kezanDensity = 1.4f;
    float pandariaDensity = 1.0f;
    float azerothSkyColour = 0.0f;
    float outlandSkyColour = 0.0f;
    float northrendSkyColour = 0.0f;
    float startingZoneSkyColour = 0.0f;
    float cataclysmSkyColour = 1.0f;
    float pandariaSkyColour = 1.0f;
    bool lamps = true;
    float lampIntensity = 1.0f;
    float lampPhase = 0.3f;
    float azerothLamps = 1.0f;
    float outlandLamps = 8.0f;
    float northrendLamps = 8.0f;
    float startingZoneLamps = 2.5f;
    float cataclysmLamps = 0.7f;
    float pandariaLamps = 1.0f;
    float shafts = 0.0f;
};

struct ZoneLayer
{
    float start;
    float density;
    float g;
    float skyFalloff;
    float emissive[3];
    float strength;
    float diffuse[3];
    float exponent;
    float upperHeight;
    float upperFalloff;
    float lowerHeight;
    float lowerFalloff;
};

static_assert(sizeof(ZoneLayer) == 4 * sizeof(float[4]), "ZoneLayer uploads as four float4 registers");

struct LayerBanks
{
    float octaves[2][4];
    float fade[3];
    float presence;
    float weights[4];
};

static_assert(sizeof(LayerBanks) == 4 * sizeof(float[4]), "LayerBanks uploads as four float4 registers");

struct ZoneFog
{
    ZoneLayer layers[kMostZoneLayers];
    LayerBanks banks[kMostZoneLayers];
    float patches[4];
    int layerCount;
    float maxDistance;
    float glow;
    LampScattering lamps;
    ShaftLight shafts;
};

struct WaterGlow
{
    float own[kMostZoneLayers][4];
    float sunlit[kMostZoneLayers][4];
    float light[4];
};

struct ZoneGrading
{
    float weight = 0.0f;
    float curve[kGradingCurveEntries] = {};
};

struct ZoneFogMoment
{
    const SkyState* sky = nullptr;
    const float* clientFogColour = nullptr;
    float farClip = 0.0f;
    double seconds = 0.0;
    bool glowFollows = false;
    bool noiseReady = false;
};

void ConfigureZoneFog(const ZoneFogSettings& settings, const std::string& dataPath, const std::string& shippedZones,
                      const std::string& ownZones);
void UpdateZoneFog(const ZoneFogSettings& settings);
bool InteriorAware();
bool UnderwaterFogOn();
bool UnderwaterBlurKept();
void BendIntoWater(float storm, float* direction);
float IndoorDensityScale(float indoors);
bool BuildZoneFog(WorldState world, const FrameInputs& inputs, const ZoneFogMoment& moment, ZoneFog& fog);
bool ResolveZoneFog(const FrameInputs& inputs, const ZoneFogMoment& moment, ZoneFog& fog);
bool ResolveWaterGlow(SkyState sky, const float* camera, const float* direction, bool glowFollows, WaterGlow& glow);
bool ResolveZoneGrading(ZoneGrading& grading);
}
