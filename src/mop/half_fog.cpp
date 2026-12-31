#include "half_fog.h"

#include "../log.h"

#include "shaders/mp_zone_fog_half.h"
#include "shaders/mp_zone_fog_half_lamps.h"

#include <algorithm>

namespace mop
{
namespace
{
constexpr unsigned kHalfScale = 2;
constexpr int kParts = 2;
constexpr DXGI_FORMAT kFormats[kParts] = {DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R16G16_FLOAT};

ID3D11Device* g_device = nullptr;
ID3D11PixelShader* g_shaders[2] = {};
ID3D11Texture2D* g_textures[kParts] = {};
ID3D11RenderTargetView* g_targets[kParts] = {};
ID3D11ShaderResourceView* g_views[kParts] = {};
unsigned g_width = 0;
unsigned g_height = 0;
bool g_failed = false;

template <typename T>
void SafeRelease(T*& object)
{
    if (object)
    {
        object->Release();
        object = nullptr;
    }
}

void ReleasePictures()
{
    for (int part = 0; part < kParts; ++part)
    {
        SafeRelease(g_views[part]);
        SafeRelease(g_targets[part]);
        SafeRelease(g_textures[part]);
    }
    g_width = 0;
    g_height = 0;
}

bool CreatePictures(unsigned width, unsigned height)
{
    ReleasePictures();
    D3D11_TEXTURE2D_DESC shape = {};
    shape.Width = width;
    shape.Height = height;
    shape.MipLevels = 1;
    shape.ArraySize = 1;
    shape.SampleDesc.Count = 1;
    shape.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    for (int part = 0; part < kParts; ++part)
    {
        shape.Format = kFormats[part];
        if (FAILED(g_device->CreateTexture2D(&shape, nullptr, &g_textures[part])) ||
            FAILED(g_device->CreateRenderTargetView(g_textures[part], nullptr, &g_targets[part])) ||
            FAILED(g_device->CreateShaderResourceView(g_textures[part], nullptr, &g_views[part])))
        {
            return false;
        }
    }
    g_width = width;
    g_height = height;
    return true;
}

bool CreateShaders()
{
    return SUCCEEDED(g_device->CreatePixelShader(g_mp_zone_fog_half, sizeof(g_mp_zone_fog_half), nullptr,
                                                 &g_shaders[0])) &&
           SUCCEEDED(g_device->CreatePixelShader(g_mp_zone_fog_half_lamps, sizeof(g_mp_zone_fog_half_lamps), nullptr,
                                                 &g_shaders[1]));
}
}

bool HalfFogReady(ID3D11Device* device, unsigned width, unsigned height)
{
    if (device != g_device)
    {
        ReleaseHalfFog();
        g_device = device;
    }
    if (g_failed)
    {
        return false;
    }
    const unsigned halfWidth = std::max((width + kHalfScale - 1) / kHalfScale, 1u);
    const unsigned halfHeight = std::max((height + kHalfScale - 1) / kHalfScale, 1u);
    if ((g_shaders[1] || CreateShaders()) &&
        ((g_width == halfWidth && g_height == halfHeight) || CreatePictures(halfWidth, halfHeight)))
    {
        return true;
    }
    ReleaseHalfFog();
    g_device = device;
    g_failed = true;
    VF_LOG_ERROR("mop: the half-size fog could not create its Direct3D resources, the fog draws at full size");
    return false;
}

HalfFogPicture DrawHalfFog(ID3D11DeviceContext* context, bool lampsLit, ID3D11ShaderResourceView* const* resources,
                           unsigned count)
{
    D3D11_VIEWPORT viewport = {};
    viewport.Width = static_cast<float>(g_width);
    viewport.Height = static_cast<float>(g_height);
    viewport.MaxDepth = 1.0f;
    context->OMSetRenderTargets(kParts, g_targets, nullptr);
    context->PSSetShaderResources(0, count, resources);
    context->RSSetViewports(1, &viewport);
    context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    context->PSSetShader(g_shaders[lampsLit], nullptr, 0);
    context->Draw(3, 0);
    return {g_views[0], g_views[1]};
}

void ReleaseHalfFog()
{
    ReleasePictures();
    SafeRelease(g_shaders[0]);
    SafeRelease(g_shaders[1]);
    g_device = nullptr;
    g_failed = false;
}
}
