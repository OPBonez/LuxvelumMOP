#pragma once

#include "frame_inputs.h"
#include "world_state.h"

#include <string>

namespace mop
{
constexpr int kMostZoneLayers = 3;

struct ZoneFogSettings
{
    bool enabled = true;
    bool glowCompensation = true;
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
    float azerothSkyColour = 0.0f;
    float outlandSkyColour = 0.0f;
    float northrendSkyColour = 0.0f;
    float startingZoneSkyColour = 0.0f;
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

struct ZoneFog
{
    ZoneLayer layers[kMostZoneLayers];
    int layerCount;
    float maxDistance;
    float glow;
};

void ConfigureZoneFog(const ZoneFogSettings& settings, const std::string& dataPath, const std::string& shippedZones,
                      const std::string& ownZones);
bool ResolveZoneFog(const FrameInputs& inputs, const SkyState* sky, bool glowFollows, const float* clientFogColour,
                    float farClip, ZoneFog& fog);
}
