#pragma once

#include "../water_types.h"

#include <d3d11.h>

#include <cstdint>
#include <vector>

namespace mop
{
struct WaterWaveSettings
{
    float height = 1.0f;
    float wind = 1.0f;

    bool operator==(const WaterWaveSettings& other) const { return height == other.height && wind == other.wind; }
};

void ConfigureWaterWaves(const WaterWaveSettings& settings, const std::vector<WaterFftTile>& tiles);
void UpdateWaterWaves(const WaterWaveSettings& settings);
void PrepareWaterWaves();
bool SimulateWaterWaves(ID3D11DeviceContext* context, uint32_t tiles);
void BindWaterWaves(ID3D11DeviceContext* context);
void ReportWaterWaves();
}
