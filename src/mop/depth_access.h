#pragma once

#include <d3d11.h>

namespace mop
{
struct DepthSurface
{
    ID3D11Texture2D* texture = nullptr;
    ID3D11ShaderResourceView* view = nullptr;
    unsigned width = 0;
    unsigned height = 0;
    unsigned sampleCount = 0;
    DXGI_FORMAT depthFormat = DXGI_FORMAT_UNKNOWN;
};

void AllowDepthAccess(bool allowed);
void ExpectSceneDepthSize(unsigned width, unsigned height);
void InstallDepthAccess(ID3D11Device* device);
void ForgetDepthSurfaces();
const DepthSurface* SceneDepth(ID3D11Device* device, unsigned width, unsigned height);
unsigned RetypedDepthTextureCount();
}
