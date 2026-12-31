#pragma once

#include "../water_data.h"

#include <d3d11.h>

#include <vector>

namespace mop
{
void ConfigureWaterFoam(const std::vector<WaterMaskLevels>& masks);
void PrepareWaterFoam();
bool WaterFoamReady(ID3D11DeviceContext* context);
int ColouredFoamSlice(int mask);
void BindWaterFoam(ID3D11DeviceContext* context);
}
