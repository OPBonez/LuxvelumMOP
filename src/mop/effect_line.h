#pragma once

#include "fog_constants.h"

namespace mop
{
struct EffectFogLine
{
    float curve[4] = {0.0f, 1.0f, 1.0f, 0.0f};
    float colour[3] = {};
    bool fogs = false;
};

void MeasureFogForEffects(const FogConstants& fog, const ZoneFog& zone);
const EffectFogLine& LineAcrossTheScreen();
EffectFogLine LineToModel(const float place[3]);
}
