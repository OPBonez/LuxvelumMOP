#pragma once

#include "client_shaders.h"

#include <d3d11.h>

namespace mop
{
void ConfigureRippleStep(float strength, float rainStrength);
ID3D11PixelShader* RippleShaderFor(ID3D11DeviceContext* context, RippleShader kind, bool ours);
void EndRippleDraw(ID3D11DeviceContext* context);
void FinishRippleFrame();
void ReportRippleStep();
}
