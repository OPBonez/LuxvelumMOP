#pragma once

#include "client_shaders.h"

#include <d3d11.h>

namespace mop
{
struct RippleSettings
{
    float strength = 0.5f;
    float rainStrength = 2.5f;
};

void ConfigureRippleStep(const RippleSettings& settings);
void UpdateRippleStep(const RippleSettings& settings);
ID3D11PixelShader* RippleShaderFor(ID3D11DeviceContext* context, RippleShader kind, bool ours);
void EndRippleDraw(ID3D11DeviceContext* context);
void FinishRippleFrame();
void ReportRippleStep();
}
