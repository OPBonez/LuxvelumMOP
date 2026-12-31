#pragma once

#include <d3d11.h>

namespace mop
{
struct GrassSettings
{
    bool wind = true;
    bool parting = true;
    float strength = 2.0f;
};

void ConfigureGrassSway(const GrassSettings& settings);
void UpdateGrassSway(const GrassSettings& settings);
void InstallGrassSway(ID3D11DeviceContext* context);
void FinishGrassFrame(ID3D11DeviceContext* context);
}
