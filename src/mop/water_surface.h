#pragma once

#include <d3d11.h>

namespace mop
{
void InstallWaterSurface(ID3D11DeviceContext* context);
void SwitchWaterView();
void FinishWaterFrame(ID3D11DeviceContext* context);
}
