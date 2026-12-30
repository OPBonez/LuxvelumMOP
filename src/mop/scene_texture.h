#pragma once

#include <d3d11.h>

namespace mop
{
ID3D11ShaderResourceView* CopyScene(ID3D11DeviceContext* context, ID3D11RenderTargetView* scene);
void ReleaseSceneTexture();
}
