#pragma once

#include <d3d11.h>

#include <cstdint>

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

enum class GrassShader
{
    None,
    Drawn,
    DepthOnly
};

struct GrassShaderChoice
{
    GrassShader kind = GrassShader::None;
    unsigned variant = 0;
};

enum class RippleShader
{
    None,
    Spread,
    Discs
};

uintptr_t ClientShaderInState(uintptr_t state);
RippleShader RippleShaderInUse(ID3D11PixelShader* shader);
GrassShaderChoice GrassShaderInUse(ID3D11VertexShader* shader);
WaterShaderChoice WaterShaderInUse(ID3D11PixelShader* shader);
const char* NameOf(WaterShader kind);
}
