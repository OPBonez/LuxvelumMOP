#pragma once

#include <d3d11.h>

#include <string>

namespace mop
{
void ConfigureWaterCurrent(float strength, const std::string& path);
void UpdateWaterCurrent(float strength);
void FillWaterCurrent(ID3D11DeviceContext* context, int mapId, const float* camera, float* constants);
void BindWaterCurrent(ID3D11DeviceContext* context);
void ReportWaterCurrent(const float* camera);
}
