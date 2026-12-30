#pragma once

#include <d3d11.h>

namespace mop
{
struct LampTable
{
    ID3D11ShaderResourceView* view = nullptr;
    float phase = 0.0f;
    float mostLight = 0.0f;
    float leastMoment = 0.0f;
    float momentRange = 0.0f;
};

constexpr float kLampFalloff[3] = {0.0f, 0.7f, 0.03f};

bool CreateLampTable(ID3D11Device* device, float phase, LampTable& table);
void ReleaseLampTable(LampTable& table);
}
