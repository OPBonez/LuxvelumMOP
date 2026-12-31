#pragma once

#include <d3d11.h>

#include <string>

namespace mop
{
struct WaterLookSettings
{
    bool enabled = true;
    float clarity = 1.0f;
    float reflections = 1.0f;
    float glint = 1.5f;
    float moonGlint = 4.8f;
    float glintWidth = 4.15f;
    float waves = 1.0f;
    float wind = 1.0f;
    float waviness = 0.35f;
    float zoneColours = 1.0f;
    float seaFoam = 0.8f;
    float riverFoam = 1.0f;
    float shoreSoftness = 1.0f;
    float current = 1.0f;
};

void ConfigureWaterLook(const WaterLookSettings& settings, const std::string& typesPath,
                        const std::string& placesPath, const std::string& currentPath);
void UpdateWaterLook(const WaterLookSettings& settings);
bool WaterLookReady(ID3D11DeviceContext* context);
bool WaterGlowKnown();
void BindWaterLook(ID3D11DeviceContext* context);
void FinishWaterLookFrame();
void ReportWaterLook();
}
