#pragma once

#include <d3d11.h>

namespace mop
{
struct NoiseTextures
{
    ID3D11ShaderResourceView* patches = nullptr;
    ID3D11ShaderResourceView* banks = nullptr;
    ID3D11SamplerState* wrap = nullptr;
};

bool CreateNoiseTextures(ID3D11Device* device, NoiseTextures& textures);
void ReleaseNoiseTextures(NoiseTextures& textures);
}
