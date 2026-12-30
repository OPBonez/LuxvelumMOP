#pragma once

#include "frame_inputs.h"
#include "lamp_table.h"
#include "../engine_lights.h"

namespace mop
{
struct LampScattering
{
    float intensity = 0.0f;
    float reach = 1.0f;
    float gain = 1.0f;
    float phase = 0.3f;
};

float LampPhase(const LampScattering& scattering);

struct LampConstants
{
    float control[4];
    float lamps[kMaxLocalPointLights][2][4];
};

static_assert(sizeof(LampConstants) == (1 + 2 * kMaxLocalPointLights) * sizeof(float[4]), "matches mp_fog_lamps.hlsli");

unsigned GatherLamps(const FrameInputs& inputs, bool inRoom, double seconds, const LampScattering& scattering,
                     const LampTable& table, LampConstants& constants);
}
