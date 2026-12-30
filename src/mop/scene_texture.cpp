#include "scene_texture.h"

#include "scene_copy.h"
#include "../log.h"

namespace mop
{
namespace
{
ID3D11Texture2D* g_copy = nullptr;
ID3D11ShaderResourceView* g_view = nullptr;
bool g_reportedNoCopy = false;

template <typename T>
void SafeRelease(T*& object)
{
    if (object)
    {
        object->Release();
        object = nullptr;
    }
}

bool HoldsShape(ID3D11Device* device, const D3D11_TEXTURE2D_DESC& shape)
{
    if (!g_view)
    {
        return false;
    }
    D3D11_TEXTURE2D_DESC held = {};
    g_copy->GetDesc(&held);
    ID3D11Device* owner = nullptr;
    g_copy->GetDevice(&owner);
    owner->Release();
    return owner == device && held.Width == shape.Width && held.Height == shape.Height && held.Format == shape.Format;
}

void Create(ID3D11Device* device, D3D11_TEXTURE2D_DESC shape)
{
    ReleaseSceneTexture();
    shape.MipLevels = 1;
    shape.ArraySize = 1;
    shape.Usage = D3D11_USAGE_DEFAULT;
    shape.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    shape.CPUAccessFlags = 0;
    shape.MiscFlags = 0;
    if (FAILED(device->CreateTexture2D(&shape, nullptr, &g_copy)) ||
        FAILED(device->CreateShaderResourceView(g_copy, nullptr, &g_view)))
    {
        ReleaseSceneTexture();
    }
}
}

ID3D11ShaderResourceView* CopyScene(ID3D11DeviceContext* context, ID3D11RenderTargetView* scene)
{
    ID3D11Resource* resource = nullptr;
    scene->GetResource(&resource);
    ID3D11Texture2D* picture = nullptr;
    resource->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&picture));
    resource->Release();
    if (!picture)
    {
        return nullptr;
    }
    D3D11_TEXTURE2D_DESC shape = {};
    picture->GetDesc(&shape);
    ID3D11Device* device = nullptr;
    context->GetDevice(&device);
    if (!HoldsShape(device, shape))
    {
        Create(device, shape);
    }
    device->Release();
    if (g_view)
    {
        SuspendSceneCopy(true);
        context->CopyResource(g_copy, picture);
        SuspendSceneCopy(false);
    }
    else if (!g_reportedNoCopy)
    {
        g_reportedNoCopy = true;
        VF_LOG_ERROR("mop: no copy of the scene could be made, format %d; the simple fog draws instead",
                     static_cast<int>(shape.Format));
    }
    picture->Release();
    return g_view;
}

void ReleaseSceneTexture()
{
    SafeRelease(g_view);
    SafeRelease(g_copy);
}
}
