#pragma once

#include <d3d11.h>

namespace mop
{
struct WorldFogSettings
{
    bool enabled = false;
    float mist = 0.004f;
    float mistHeight = 12.0f;
    float haze = 0.0008f;
    float hazeHeight = 120.0f;
    float lightGlow = 0.6f;
};

void ConfigureWorldFog(const WorldFogSettings& settings);
bool WorldFogEnabled();
void DrawWorldFog(ID3D11DeviceContext* context, ID3D11RenderTargetView* scene);
void FinishFogFrame(ID3D11DeviceContext* context, IDXGISwapChain* swapChain, HWND window);
}
