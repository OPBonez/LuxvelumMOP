#include "depth_access.h"

#include "vtable_hook.h"
#include "../log.h"

#include <map>

namespace mop
{
namespace
{
constexpr size_t kCreateTexture2DSlot = 5;
constexpr size_t kCreateDepthStencilViewSlot = 10;

using CreateTexture2DFn = HRESULT(STDMETHODCALLTYPE*)(ID3D11Device*, const D3D11_TEXTURE2D_DESC*,
                                                      const D3D11_SUBRESOURCE_DATA*, ID3D11Texture2D**);
using CreateDepthStencilViewFn = HRESULT(STDMETHODCALLTYPE*)(ID3D11Device*, ID3D11Resource*,
                                                             const D3D11_DEPTH_STENCIL_VIEW_DESC*,
                                                             ID3D11DepthStencilView**);

CreateTexture2DFn g_realCreateTexture2D = nullptr;
CreateDepthStencilViewFn g_realCreateDepthStencilView = nullptr;

struct RetypedDepth
{
    DXGI_FORMAT depthFormat = DXGI_FORMAT_UNKNOWN;
    DXGI_FORMAT shaderFormat = DXGI_FORMAT_UNKNOWN;
    unsigned width = 0;
    unsigned height = 0;
    unsigned sampleCount = 0;
};

CRITICAL_SECTION g_lock;
bool g_lockReady = false;
std::map<ID3D11Resource*, RetypedDepth> g_retyped;
DepthSurface g_scene;
unsigned g_retypedCount = 0;
bool g_allowed = true;

struct DepthFormats
{
    DXGI_FORMAT depth;
    DXGI_FORMAT typeless;
    DXGI_FORMAT shader;
};

const DepthFormats kDepthFormats[] = {
    {DXGI_FORMAT_D16_UNORM, DXGI_FORMAT_R16_TYPELESS, DXGI_FORMAT_R16_UNORM},
    {DXGI_FORMAT_D24_UNORM_S8_UINT, DXGI_FORMAT_R24G8_TYPELESS, DXGI_FORMAT_R24_UNORM_X8_TYPELESS},
    {DXGI_FORMAT_D32_FLOAT, DXGI_FORMAT_R32_TYPELESS, DXGI_FORMAT_R32_FLOAT},
    {DXGI_FORMAT_D32_FLOAT_S8X24_UINT, DXGI_FORMAT_R32G8X24_TYPELESS, DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS},
};

const DepthFormats* FormatsFor(DXGI_FORMAT depth)
{
    for (const auto& entry : kDepthFormats)
    {
        if (entry.depth == depth)
        {
            return &entry;
        }
    }
    return nullptr;
}

void EnsureLock()
{
    if (!g_lockReady)
    {
        InitializeCriticalSection(&g_lock);
        g_lockReady = true;
    }
}

void ReleaseScene()
{
    if (g_scene.view)
    {
        g_scene.view->Release();
    }
    g_scene = DepthSurface();
}

HRESULT STDMETHODCALLTYPE CreateTexture2DWrapper(ID3D11Device* device, const D3D11_TEXTURE2D_DESC* description,
                                                 const D3D11_SUBRESOURCE_DATA* initial, ID3D11Texture2D** texture)
{
    if (!g_allowed || !description || (description->BindFlags & D3D11_BIND_DEPTH_STENCIL) == 0)
    {
        return g_realCreateTexture2D(device, description, initial, texture);
    }

    const DepthFormats* formats = FormatsFor(description->Format);
    if (!formats || (description->BindFlags & D3D11_BIND_SHADER_RESOURCE) != 0 ||
        description->Usage != D3D11_USAGE_DEFAULT)
    {
        return g_realCreateTexture2D(device, description, initial, texture);
    }

    D3D11_TEXTURE2D_DESC readable = *description;
    readable.Format = formats->typeless;
    readable.BindFlags |= D3D11_BIND_SHADER_RESOURCE;

    HRESULT hr = g_realCreateTexture2D(device, &readable, initial, texture);
    if (FAILED(hr))
    {
        return g_realCreateTexture2D(device, description, initial, texture);
    }

    if (texture && *texture)
    {
        RetypedDepth record;
        record.depthFormat = description->Format;
        record.shaderFormat = formats->shader;
        record.width = description->Width;
        record.height = description->Height;
        record.sampleCount = description->SampleDesc.Count;

        EnsureLock();
        EnterCriticalSection(&g_lock);
        if (g_retyped.find(*texture) == g_retyped.end())
        {
            (*texture)->AddRef();
        }
        g_retyped[*texture] = record;
        ++g_retypedCount;
        LeaveCriticalSection(&g_lock);

        VF_LOG_DEBUG("mop: depth texture %p made readable, %ux%u, %u sample(s), format %d", static_cast<void*>(*texture),
                     record.width, record.height, record.sampleCount, static_cast<int>(record.depthFormat));
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE CreateDepthStencilViewWrapper(ID3D11Device* device, ID3D11Resource* resource,
                                                        const D3D11_DEPTH_STENCIL_VIEW_DESC* description,
                                                        ID3D11DepthStencilView** view)
{
    RetypedDepth record;
    bool retyped = false;

    EnsureLock();
    EnterCriticalSection(&g_lock);
    const auto found = g_retyped.find(resource);
    if (found != g_retyped.end())
    {
        record = found->second;
        retyped = true;
    }
    LeaveCriticalSection(&g_lock);

    if (!retyped || (description && description->Format != DXGI_FORMAT_UNKNOWN))
    {
        return g_realCreateDepthStencilView(device, resource, description, view);
    }

    D3D11_DEPTH_STENCIL_VIEW_DESC supplied = {};
    if (description)
    {
        supplied = *description;
    }
    else
    {
        supplied.ViewDimension =
            record.sampleCount > 1 ? D3D11_DSV_DIMENSION_TEXTURE2DMS : D3D11_DSV_DIMENSION_TEXTURE2D;
    }
    supplied.Format = record.depthFormat;

    return g_realCreateDepthStencilView(device, resource, &supplied, view);
}
}

void AllowDepthAccess(bool allowed)
{
    g_allowed = allowed;
}

void InstallDepthAccess(ID3D11Device* device)
{
    if (!g_allowed || !device || g_realCreateTexture2D)
    {
        return;
    }

    void* texture = HookVtableSlot(device, kCreateTexture2DSlot, reinterpret_cast<void*>(&CreateTexture2DWrapper));
    void* depthView =
        HookVtableSlot(device, kCreateDepthStencilViewSlot, reinterpret_cast<void*>(&CreateDepthStencilViewWrapper));

    if (!texture || !depthView)
    {
        VF_LOG_ERROR("mop: the device's texture creation could not be hooked for depth access");
        return;
    }

    g_realCreateTexture2D = reinterpret_cast<CreateTexture2DFn>(texture);
    g_realCreateDepthStencilView = reinterpret_cast<CreateDepthStencilViewFn>(depthView);
    VF_LOG_INFO("mop: CreateTexture2D and CreateDepthStencilView hooked for depth access");
}

void ForgetDepthSurfaces()
{
    EnsureLock();
    EnterCriticalSection(&g_lock);
    ReleaseScene();
    for (auto& entry : g_retyped)
    {
        entry.first->Release();
    }
    g_retyped.clear();
    LeaveCriticalSection(&g_lock);
}

const DepthSurface* SceneDepth(ID3D11Device* device, unsigned width, unsigned height)
{
    if (!device || width == 0 || height == 0)
    {
        return nullptr;
    }

    EnsureLock();
    EnterCriticalSection(&g_lock);

    if (g_scene.view && g_scene.width == width && g_scene.height == height)
    {
        LeaveCriticalSection(&g_lock);
        return &g_scene;
    }

    ID3D11Resource* match = nullptr;
    RetypedDepth record;
    for (const auto& entry : g_retyped)
    {
        if (entry.second.width == width && entry.second.height == height)
        {
            match = entry.first;
            record = entry.second;
        }
    }

    if (!match)
    {
        LeaveCriticalSection(&g_lock);
        return nullptr;
    }

    ReleaseScene();

    D3D11_SHADER_RESOURCE_VIEW_DESC description = {};
    description.Format = record.shaderFormat;
    if (record.sampleCount > 1)
    {
        description.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
    }
    else
    {
        description.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        description.Texture2D.MipLevels = 1;
    }

    ID3D11ShaderResourceView* view = nullptr;
    const HRESULT hr = device->CreateShaderResourceView(match, &description, &view);
    if (FAILED(hr))
    {
        VF_LOG_ERROR("mop: the depth texture could not be viewed, hr 0x%08X", static_cast<unsigned>(hr));
        LeaveCriticalSection(&g_lock);
        return nullptr;
    }

    g_scene.texture = static_cast<ID3D11Texture2D*>(match);
    g_scene.view = view;
    g_scene.width = record.width;
    g_scene.height = record.height;
    g_scene.sampleCount = record.sampleCount;
    g_scene.depthFormat = record.depthFormat;

    VF_LOG_INFO("mop: scene depth is texture %p, %ux%u, %u sample(s)", static_cast<void*>(match), record.width,
                record.height, record.sampleCount);

    LeaveCriticalSection(&g_lock);
    return &g_scene;
}

unsigned RetypedDepthTextureCount()
{
    return g_retypedCount;
}
}
