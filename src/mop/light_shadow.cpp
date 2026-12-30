#include "light_shadow.h"

#include "../log.h"

#include "shaders/mp_light_shadow.h"
#include "shaders/mp_light_shadow_blur.h"
#include "shaders/mp_light_shadow_centre.h"

#include <algorithm>

namespace mop
{
namespace
{
constexpr unsigned kShadowScale = 6;
constexpr int kParts = 2;
constexpr int kPictures = 2;

struct Picture
{
    ID3D11Texture2D* textures[kParts] = {};
    ID3D11RenderTargetView* targets[kParts] = {};
    ID3D11ShaderResourceView* views[kParts] = {};
};

ID3D11Device* g_device = nullptr;
ID3D11PixelShader* g_shadow = nullptr;
ID3D11PixelShader* g_blur = nullptr;
ID3D11PixelShader* g_centre = nullptr;
Picture g_pictures[kPictures];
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
    for (Picture& picture : g_pictures)
    {
        for (int part = 0; part < kParts; ++part)
        {
            SafeRelease(picture.views[part]);
            SafeRelease(picture.targets[part]);
            SafeRelease(picture.textures[part]);
        }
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
    shape.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    shape.SampleDesc.Count = 1;
    shape.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    for (Picture& picture : g_pictures)
    {
        for (int part = 0; part < kParts; ++part)
        {
            if (FAILED(g_device->CreateTexture2D(&shape, nullptr, &picture.textures[part])) ||
                FAILED(g_device->CreateRenderTargetView(picture.textures[part], nullptr, &picture.targets[part])) ||
                FAILED(g_device->CreateShaderResourceView(picture.textures[part], nullptr, &picture.views[part])))
            {
                return false;
            }
        }
    }
    g_width = width;
    g_height = height;
    return true;
}

bool CreateShaders()
{
    return SUCCEEDED(g_device->CreatePixelShader(g_mp_light_shadow, sizeof(g_mp_light_shadow), nullptr, &g_shadow)) &&
           SUCCEEDED(g_device->CreatePixelShader(g_mp_light_shadow_blur, sizeof(g_mp_light_shadow_blur), nullptr,
                                                 &g_blur)) &&
           SUCCEEDED(g_device->CreatePixelShader(g_mp_light_shadow_centre, sizeof(g_mp_light_shadow_centre), nullptr,
                                                 &g_centre));
}

void DrawInto(ID3D11DeviceContext* context, const Picture& picture, ID3D11PixelShader* shader,
              ID3D11ShaderResourceView* const (&read)[kParts])
{
    ID3D11ShaderResourceView* const none[kParts] = {};
    context->PSSetShaderResources(0, kParts, none);
    context->OMSetRenderTargets(kParts, picture.targets, nullptr);
    context->PSSetShader(shader, nullptr, 0);
    context->PSSetShaderResources(0, kParts, read);
    context->Draw(3, 0);
}
}

bool LightShadowReady(ID3D11Device* device, unsigned width, unsigned height)
{
    if (device != g_device)
    {
        ReleaseLightShadow();
        g_device = device;
    }
    if (g_failed)
    {
        return false;
    }
    const unsigned shadowWidth = std::max((width + kShadowScale - 1) / kShadowScale, 1u);
    const unsigned shadowHeight = std::max((height + kShadowScale - 1) / kShadowScale, 1u);
    if ((g_centre || CreateShaders()) &&
        ((g_width == shadowWidth && g_height == shadowHeight) || CreatePictures(shadowWidth, shadowHeight)))
    {
        return true;
    }
    ReleaseLightShadow();
    g_device = device;
    g_failed = true;
    VF_LOG_ERROR("mop: the shadow of the sun and moon could not create its Direct3D resources");
    return false;
}

LightShadow DrawLightShadow(ID3D11DeviceContext* context, ID3D11ShaderResourceView* depth)
{
    D3D11_VIEWPORT viewport = {};
    viewport.Width = static_cast<float>(g_width);
    viewport.Height = static_cast<float>(g_height);
    viewport.MaxDepth = 1.0f;
    ID3D11SamplerState* const clamped = nullptr;
    context->RSSetViewports(1, &viewport);
    context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    context->PSSetSamplers(0, 1, &clamped);
    DrawInto(context, g_pictures[0], g_shadow, {depth, nullptr});
    DrawInto(context, g_pictures[1], g_blur, g_pictures[0].views);
    DrawInto(context, g_pictures[0], g_centre, g_pictures[1].views);
    return {g_pictures[0].views[0], g_pictures[0].views[1]};
}

void ReleaseLightShadow()
{
    ReleasePictures();
    SafeRelease(g_centre);
    SafeRelease(g_blur);
    SafeRelease(g_shadow);
    g_device = nullptr;
    g_failed = false;
}
}
