#include "water_foam.h"

#include "../log.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <iterator>

namespace mop
{
namespace
{
constexpr UINT kFirstFoamSlot = 19;

struct Layers
{
    ID3D11Texture2D* object = nullptr;
    ID3D11ShaderResourceView* read = nullptr;
};

const std::vector<WaterMaskLevels>* g_masks = nullptr;
std::vector<std::vector<uint8_t>> g_coverage;
std::vector<const WaterMaskLevels*> g_coloured;
uint32_t g_side = 0;
std::atomic<bool> g_prepared = false;
ID3D11Device* g_device = nullptr;
bool g_failed = false;
Layers g_coverageLayers;
Layers g_colourLayers;

void Release(Layers& layers)
{
    if (layers.read)
    {
        layers.read->Release();
        layers.read = nullptr;
    }
    if (layers.object)
    {
        layers.object->Release();
        layers.object = nullptr;
    }
}

UINT LevelsOf(uint32_t side)
{
    UINT levels = 0;
    for (; side > 0; side >>= 1)
    {
        ++levels;
    }
    return levels;
}

bool MakeLayers(ID3D11Device* device, DXGI_FORMAT format, uint32_t side, UINT texelBytes,
                const std::vector<const uint8_t*>& contents, Layers& layers)
{
    const UINT levels = LevelsOf(side);
    std::vector<D3D11_SUBRESOURCE_DATA> data(contents.size());
    for (size_t index = 0; index < contents.size(); ++index)
    {
        data[index].pSysMem = contents[index];
        data[index].SysMemPitch = (side >> (index % levels)) * texelBytes;
    }
    D3D11_TEXTURE2D_DESC shape = {};
    shape.Width = side;
    shape.Height = side;
    shape.MipLevels = levels;
    shape.ArraySize = static_cast<UINT>(contents.size()) / levels;
    shape.Format = format;
    shape.SampleDesc.Count = 1;
    shape.Usage = D3D11_USAGE_IMMUTABLE;
    shape.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SHADER_RESOURCE_VIEW_DESC read = {};
    read.Format = format;
    read.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
    read.Texture2DArray.MipLevels = levels;
    read.Texture2DArray.ArraySize = shape.ArraySize;
    return SUCCEEDED(device->CreateTexture2D(&shape, data.data(), &layers.object)) &&
           SUCCEEDED(device->CreateShaderResourceView(layers.object, &read, &layers.read));
}

bool MakeResources(ID3D11Device* device)
{
    std::vector<const uint8_t*> coverage;
    for (const std::vector<uint8_t>& level : g_coverage)
    {
        coverage.push_back(level.data());
    }
    std::vector<const uint8_t*> colours;
    for (const WaterMaskLevels* mask : g_coloured)
    {
        for (const std::vector<uint8_t>& level : mask->levels)
        {
            colours.push_back(level.data());
        }
    }
    return MakeLayers(device, DXGI_FORMAT_R8_UNORM, g_side, kCoverageTexelBytes, coverage, g_coverageLayers) &&
           (g_coloured.empty() || MakeLayers(device, DXGI_FORMAT_B8G8R8A8_UNORM, g_coloured[0]->info.size,
                                             kColouredTexelBytes, colours, g_colourLayers));
}

bool FormsLayer(const WaterMaskLevels& mask)
{
    return mask.coloured && mask.levels.size() == LevelsOf(mask.info.size) &&
           (g_coloured.empty() || mask.info.size == g_coloured[0]->info.size);
}
}

void ConfigureWaterFoam(const std::vector<WaterMaskLevels>& masks)
{
    g_masks = &masks;
    g_coloured.clear();
    g_side = 0;
    for (const WaterMaskLevels& mask : masks)
    {
        g_side = std::max(g_side, mask.info.size);
        if (FormsLayer(mask))
        {
            g_coloured.push_back(&mask);
        }
    }
}

void PrepareWaterFoam()
{
    if (!g_masks || g_masks->empty())
    {
        return;
    }
    for (const WaterMaskLevels& mask : *g_masks)
    {
        if (mask.levels.size() != LevelsOf(mask.info.size))
        {
            g_coverage.clear();
            VF_LOG_ERROR("mop: a foam pattern lacks its smaller sizes, the water has no foam");
            return;
        }
        for (uint32_t side = g_side; side > 0; side >>= 1)
        {
            g_coverage.push_back(CoverageLevel(mask, side));
        }
    }
    g_prepared = true;
}

bool WaterFoamReady(ID3D11DeviceContext* context)
{
    if (!g_prepared)
    {
        return false;
    }
    ID3D11Device* device = nullptr;
    context->GetDevice(&device);
    device->Release();
    if (device == g_device)
    {
        return !g_failed;
    }
    Release(g_coverageLayers);
    Release(g_colourLayers);
    g_device = device;
    g_failed = !MakeResources(device);
    if (g_failed)
    {
        Release(g_coverageLayers);
        Release(g_colourLayers);
        VF_LOG_ERROR("mop: the foam patterns could not be made, the water has no foam");
        return false;
    }
    VF_LOG_INFO("mop: the water's foam ready, %d pattern(s) of %u, %d with their own colours",
                static_cast<int>(g_masks->size()), g_side, static_cast<int>(g_coloured.size()));
    return true;
}

int ColouredFoamSlice(int mask)
{
    const auto found = std::find(g_coloured.begin(), g_coloured.end(), &(*g_masks)[mask]);
    return found == g_coloured.end() ? -1 : static_cast<int>(found - g_coloured.begin());
}

void BindWaterFoam(ID3D11DeviceContext* context)
{
    ID3D11ShaderResourceView* const layers[] = {g_coverageLayers.read, g_colourLayers.read};
    context->PSSetShaderResources(kFirstFoamSlot, static_cast<UINT>(std::size(layers)), layers);
}
}
