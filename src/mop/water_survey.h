#pragma once

#include "client_shaders.h"

#include <d3d11.h>

namespace mop
{
void SurveyWaterDraw(ID3D11DeviceContext* context, const WaterShaderChoice& choice);
void FinishSurveyFrame();
}
