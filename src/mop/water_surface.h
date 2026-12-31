#pragma once

#include <d3d11.h>

namespace mop
{
enum class WaterView
{
    Own,
    Client,
    Test
};

void InstallWaterSurface(ID3D11DeviceContext* context);
void SwitchWaterView();
void ShowWaterView(WaterView view);
WaterView ShownWaterView();
void FinishWaterFrame(ID3D11DeviceContext* context);
}
