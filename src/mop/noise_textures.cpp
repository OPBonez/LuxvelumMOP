#include "noise_textures.h"

#include "../noise_volume.h"

#include <vector>

namespace mop
{
namespace
{
constexpr UINT kPatchMips = 6;

struct Volume
{
    UINT size;
    std::vector<std::vector<BYTE>> levels;
};

std::vector<BYTE> Halved(const std::vector<BYTE>& finer, UINT finerSize)
{
    const UINT size = finerSize / 2;
    std::vector<BYTE> texels(static_cast<size_t>(size) * size * size);
    for (UINT z = 0; z < size; ++z)
    {
        for (UINT y = 0; y < size; ++y)
        {
            for (UINT x = 0; x < size; ++x)
            {
                unsigned sum = 0;
                for (UINT corner = 0; corner < 8; ++corner)
                {
                    sum += finer[2 * x + (corner & 1u) +
                                 finerSize * (2 * y + ((corner >> 1) & 1u) + finerSize * (2 * z + (corner >> 2)))];
                }
                texels[x + size * (y + size * z)] = static_cast<BYTE>((sum + 4) / 8);
            }
        }
    }
    return texels;
}

template <typename Texel>
std::vector<BYTE> Filled(UINT size, Texel texel)
{
    std::vector<BYTE> texels(static_cast<size_t>(size) * size * size);
    for (UINT z = 0; z < size; ++z)
    {
        for (UINT y = 0; y < size; ++y)
        {
            for (UINT x = 0; x < size; ++x)
            {
                texels[x + size * (y + size * z)] = texel(x, y, z);
            }
        }
    }
    return texels;
}

Volume PatchVolume()
{
    Volume volume = {kDensityNoiseSize, {}};
    volume.levels.push_back(Filled(kDensityNoiseSize, &DensityNoiseTexel));
    for (UINT level = 1; level < kPatchMips; ++level)
    {
        volume.levels.push_back(Halved(volume.levels.back(), kDensityNoiseSize >> (level - 1)));
    }
    return volume;
}

Volume BankVolume()
{
    Volume volume = {kAuthoredNoiseSize, {}};
    for (UINT level = 0; level < kAuthoredNoiseMips; ++level)
    {
        volume.levels.push_back(Filled(kAuthoredNoiseSize >> level, [level](UINT x, UINT y, UINT z) {
            return AuthoredNoiseMipTexel(level, x, y, z);
        }));
    }
    return volume;
}

ID3D11ShaderResourceView* Upload(ID3D11Device* device, const Volume& volume)
{
    std::vector<D3D11_SUBRESOURCE_DATA> data;
    for (size_t level = 0; level < volume.levels.size(); ++level)
    {
        const UINT size = volume.size >> level;
        data.push_back({volume.levels[level].data(), size, size * size});
    }
    D3D11_TEXTURE3D_DESC shape = {};
    shape.Width = volume.size;
    shape.Height = volume.size;
    shape.Depth = volume.size;
    shape.MipLevels = static_cast<UINT>(volume.levels.size());
    shape.Format = DXGI_FORMAT_R8_UNORM;
    shape.Usage = D3D11_USAGE_IMMUTABLE;
    shape.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ID3D11Texture3D* texture = nullptr;
    ID3D11ShaderResourceView* view = nullptr;
    if (SUCCEEDED(device->CreateTexture3D(&shape, data.data(), &texture)))
    {
        device->CreateShaderResourceView(texture, nullptr, &view);
        texture->Release();
    }
    return view;
}
}

bool CreateNoiseTextures(ID3D11Device* device, NoiseTextures& textures)
{
    D3D11_SAMPLER_DESC wrap = {};
    wrap.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    wrap.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;
    wrap.AddressV = D3D11_TEXTURE_ADDRESS_WRAP;
    wrap.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    wrap.ComparisonFunc = D3D11_COMPARISON_NEVER;
    wrap.MaxLOD = D3D11_FLOAT32_MAX;
    textures.patches = Upload(device, PatchVolume());
    textures.banks = Upload(device, BankVolume());
    device->CreateSamplerState(&wrap, &textures.wrap);
    if (textures.patches && textures.banks && textures.wrap)
    {
        return true;
    }
    ReleaseNoiseTextures(textures);
    return false;
}

void ReleaseNoiseTextures(NoiseTextures& textures)
{
    if (textures.patches)
    {
        textures.patches->Release();
    }
    if (textures.banks)
    {
        textures.banks->Release();
    }
    if (textures.wrap)
    {
        textures.wrap->Release();
    }
    textures = {};
}
}
