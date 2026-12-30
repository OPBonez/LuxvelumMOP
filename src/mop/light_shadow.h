#pragma once

#include <d3d11.h>

namespace mop
{
struct LightShadow
{
    ID3D11ShaderResourceView* nearer = nullptr;
    ID3D11ShaderResourceView* farther = nullptr;
};

bool LightShadowReady(ID3D11Device* device, unsigned width, unsigned height);
LightShadow DrawLightShadow(ID3D11DeviceContext* context, ID3D11ShaderResourceView* depth);
void ReleaseLightShadow();
}
