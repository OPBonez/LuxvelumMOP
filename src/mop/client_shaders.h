#pragma once

#include <d3d11.h>

namespace mop
{
enum class WaterShader
{
    None,
    FromAbove,
    FromBelow,
    FogFromAbove,
};

constexpr int kWaterShaderKinds = 4;

struct WaterShaderChoice
{
    WaterShader kind = WaterShader::None;
    unsigned variant = 0;
};

WaterShaderChoice WaterShaderInUse(ID3D11PixelShader* shader);
const char* NameOf(WaterShader kind);
}
