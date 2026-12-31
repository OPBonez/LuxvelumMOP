#pragma once

#include <d3d11.h>

namespace mop
{
struct HalfFogPicture
{
    ID3D11ShaderResourceView* light = nullptr;
    ID3D11ShaderResourceView* reach = nullptr;
};

bool HalfFogReady(ID3D11Device* device, unsigned width, unsigned height);
HalfFogPicture DrawHalfFog(ID3D11DeviceContext* context, bool lampsLit, ID3D11ShaderResourceView* const* resources,
                           unsigned count);
void ReleaseHalfFog();
}
