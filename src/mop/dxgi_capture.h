#pragma once

#include <d3d11.h>
#include <dxgi.h>

namespace mop
{
struct RenderTarget
{
    IDXGISwapChain* swapChain = nullptr;
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    HWND window = nullptr;
    unsigned width = 0;
    unsigned height = 0;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    unsigned sampleCount = 0;
};

void* InstallFactoryWrapper(void* realCreateFactory);
const RenderTarget& CapturedRenderTarget();
}
