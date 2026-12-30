#pragma once

#include "zone_fog.h"

namespace mop
{
struct FogConstants
{
    float right[4];
    float up[4];
    float forward[4];
    float camera[4];
    float projection[4];
    float light[4];
    float colour[4];
    float screen[4];
    float layers[4];
    float ground[4];
    float march[4];
    ZoneLayer zoneLayers[kMostZoneLayers];
};

struct NoiseConstants
{
    float patches[4];
    LayerBanks layers[kMostZoneLayers];
};

static_assert(sizeof(FogConstants) == (11 + 4 * kMostZoneLayers) * sizeof(float[4]), "matches mp_fog_frame.hlsli");
static_assert(sizeof(NoiseConstants) == (1 + 4 * kMostZoneLayers) * sizeof(float[4]), "matches mp_fog_noise.hlsli");
}
