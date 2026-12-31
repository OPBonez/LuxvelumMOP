#include "water_current.h"

#include "../log.h"
#include "../water_flow.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace mop
{
namespace
{
constexpr UINT kMapSlot = 21;
constexpr float kFlowDecode = 1.9921875f / 255.0f;
constexpr float kFlowSpeedScale = 0.70710677f;
constexpr float kMostStrength = 2.0f;

float g_strength = 0.0f;
WaterFlowData g_data;
FlowWindow g_window;
std::vector<FlowTexel> g_texels;
ID3D11Device* g_device = nullptr;
bool g_failed = false;
bool g_filled = false;
ID3D11Texture2D* g_map = nullptr;
ID3D11ShaderResourceView* g_view = nullptr;

void ReleaseMap()
{
    if (g_view)
    {
        g_view->Release();
        g_view = nullptr;
    }
    if (g_map)
    {
        g_map->Release();
        g_map = nullptr;
    }
    g_filled = false;
}

bool EnsureMap(ID3D11DeviceContext* context)
{
    ID3D11Device* device = nullptr;
    context->GetDevice(&device);
    device->Release();
    if (device == g_device)
    {
        return !g_failed;
    }
    ReleaseMap();
    g_device = device;
    D3D11_TEXTURE2D_DESC shape = {};
    shape.Width = kFlowWindowTexels;
    shape.Height = kFlowWindowTexels;
    shape.MipLevels = 1;
    shape.ArraySize = 1;
    shape.Format = DXGI_FORMAT_R8G8_UNORM;
    shape.SampleDesc.Count = 1;
    shape.Usage = D3D11_USAGE_DEFAULT;
    shape.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    g_failed = FAILED(device->CreateTexture2D(&shape, nullptr, &g_map)) ||
               FAILED(device->CreateShaderResourceView(g_map, nullptr, &g_view));
    if (g_failed)
    {
        ReleaseMap();
        VF_LOG_ERROR("mop: the map of the rivers' flow could not be made, the rivers stay still");
    }
    return !g_failed;
}

void FillMap(ID3D11DeviceContext* context, const FlowWindow& window)
{
    g_texels.resize(static_cast<size_t>(kFlowWindowTexels) * kFlowWindowTexels);
    for (int y = 0; y < kFlowWindowTiles; ++y)
    {
        for (int x = 0; x < kFlowWindowTiles; ++x)
        {
            const size_t corner = (static_cast<size_t>(y) * kFlowWindowTexels + x) * kFlowTileTexels;
            g_data.CopyTile(window.mapId, window.first.x + x, window.first.y + y, g_texels.data() + corner,
                            kFlowWindowTexels);
        }
    }
    context->UpdateSubresource(g_map, 0, nullptr, g_texels.data(), kFlowWindowTexels * sizeof(FlowTexel), 0);
    VF_LOG_INFO("mop: the rivers' flow on map %d, tiles %d_%d to %d_%d around the camera", window.mapId,
                window.first.x, window.first.y, window.first.x + kFlowWindowTiles - 1,
                window.first.y + kFlowWindowTiles - 1);
}

float SpeedAt(const float* place)
{
    const float x = (kAdtGridOriginYards - place[1]) / kAdtTileYards - static_cast<float>(g_window.first.x);
    const float y = (kAdtGridOriginYards - place[0]) / kAdtTileYards - static_cast<float>(g_window.first.y);
    const int column = static_cast<int>(x * kFlowTileTexels);
    const int row = static_cast<int>(y * kFlowTileTexels);
    if (column < 0 || row < 0 || column >= kFlowWindowTexels || row >= kFlowWindowTexels)
    {
        return 0.0f;
    }
    const FlowTexel& texel = g_texels[static_cast<size_t>(row) * kFlowWindowTexels + column];
    return std::hypot(static_cast<float>(texel.red) * kFlowDecode - 1.0f,
                      static_cast<float>(texel.green) * kFlowDecode - 1.0f) *
           kFlowSpeedScale * g_strength;
}

double Seconds()
{
    LARGE_INTEGER frequency;
    LARGE_INTEGER now;
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&now);
    return static_cast<double>(now.QuadPart) / static_cast<double>(frequency.QuadPart);
}
}

void ConfigureWaterCurrent(float strength, const std::string& path)
{
    UpdateWaterCurrent(strength);
    g_data.Load(path);
}

void UpdateWaterCurrent(float strength)
{
    g_strength = std::clamp(strength, 0.0f, kMostStrength);
}

void FillWaterCurrent(ID3D11DeviceContext* context, int mapId, const float* camera, float* constants)
{
    constants[2] = 0.0f;
    if (!g_data.Loaded())
    {
        return;
    }
    FlowWindow window = g_data.WindowAround(mapId, camera);
    if (!window.anyFlow || !EnsureMap(context))
    {
        g_window = {};
        g_filled = false;
        return;
    }
    if (!g_filled || !window.SamePlace(g_window))
    {
        FillMap(context, window);
    }
    g_window = window;
    g_filled = true;
    const double seconds = Seconds();
    constants[0] = static_cast<float>(window.first.x);
    constants[1] = static_cast<float>(window.first.y);
    constants[2] = g_strength;
    constants[3] = static_cast<float>(seconds - std::floor(seconds));
}

void BindWaterCurrent(ID3D11DeviceContext* context)
{
    context->PSSetShaderResources(kMapSlot, 1, &g_view);
}

void ReportWaterCurrent(const float* camera)
{
    if (g_filled)
    {
        VF_LOG_INFO("mop:   the rivers flow near here, at the camera with speed %.3f", SpeedAt(camera));
    }
}
}
