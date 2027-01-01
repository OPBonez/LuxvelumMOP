#pragma once

#include <d3d11.h>

namespace mop
{
struct WorldFogSettings
{
    bool enabled = false;
    bool lightShadow = true;
    bool halfSize = true;
    bool effectsApart = true;
    float mist = 0.0015f;
    float mistHeight = 12.0f;
    float haze = 0.0004f;
    float hazeHeight = 120.0f;
    float lightGlow = 0.3f;
};

enum class FogSwitch
{
    Fog,
    ZoneFog,
    StormTest,
    Shafts
};

void ConfigureWorldFog(const WorldFogSettings& settings);
void UpdateWorldFog(const WorldFogSettings& settings);
bool FogSwitchOn(FogSwitch part);
void FlipFogSwitch(FogSwitch part);
bool WorldFogEnabled();
bool ZoneFogShown();
bool EffectsKeepTheirOwnFog();
bool StormShownAsTest();
void DrawWorldFog(ID3D11DeviceContext* context, ID3D11RenderTargetView* scene);
void FinishFogFrame(ID3D11DeviceContext* context, IDXGISwapChain* swapChain, HWND window);
}
