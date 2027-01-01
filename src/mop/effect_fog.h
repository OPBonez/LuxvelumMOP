#pragma once

#include "fog_constants.h"

#include <d3d11.h>

namespace mop
{
void KeepFogForEffects(const FogConstants& fog, const ZoneFog& zone);
void BeforeEffectDraw(ID3D11DeviceContext* context);
void EndEffectDraws(ID3D11DeviceContext* context);
void FinishEffectFrame(ID3D11DeviceContext* context);
}
