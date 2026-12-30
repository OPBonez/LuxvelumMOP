#pragma once

#include <d3d11.h>

namespace mop
{
void BeginFogTimer(ID3D11DeviceContext* context);
void EndFogTimer(ID3D11DeviceContext* context);
float TakeFogMilliseconds(unsigned& frames);
void ReleaseFogTimer();
}
