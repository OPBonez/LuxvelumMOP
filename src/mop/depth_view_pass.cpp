#include "depth_view_pass.h"

#include "depth_access.h"
#include "depth_selection.h"
#include "pipeline_state.h"
#include "../log.h"

#include "shaders/mp_fullscreen_vs.h"
#include "shaders/mp_depth_view.h"
#include "shaders/mp_depth_view_ms.h"

namespace mop
{
namespace
{
bool g_enabled = false;
ID3D11VertexShader* g_vertexShader = nullptr;
ID3D11PixelShader* g_singleSample = nullptr;
ID3D11PixelShader* g_multiSample = nullptr;
ID3D11DepthStencilState* g_depthState = nullptr;
ID3D11RasterizerState* g_rasteriserState = nullptr;
ID3D11Buffer* g_constants = nullptr;
ID3D11RenderTargetView* g_backBufferView = nullptr;
ID3D11Device* g_resourceDevice = nullptr;
bool g_resourcesFailed = false;
bool g_reportedFirstFrame = false;
const void* g_reportedSource = nullptr;
unsigned g_calledTimes = 0;
unsigned g_drewTimes = 0;
unsigned g_noTarget = 0;
unsigned g_resourcesUnavailable = 0;
unsigned g_noDepth = 0;
unsigned g_noBackBuffer = 0;
bool g_reportedFromSnapshot = false;

template <typename T>
void SafeRelease(T*& object)
{
    if (object)
    {
        object->Release();
        object = nullptr;
    }
}

bool CreateResources(ID3D11Device* device)
{
    if (FAILED(device->CreateVertexShader(g_mp_fullscreen_vs, sizeof(g_mp_fullscreen_vs), nullptr, &g_vertexShader)))
    {
        return false;
    }
    if (FAILED(device->CreatePixelShader(g_mp_depth_view, sizeof(g_mp_depth_view), nullptr, &g_singleSample)))
    {
        return false;
    }
    if (FAILED(device->CreatePixelShader(g_mp_depth_view_ms, sizeof(g_mp_depth_view_ms), nullptr, &g_multiSample)))
    {
        return false;
    }

    D3D11_DEPTH_STENCIL_DESC depth = {};
    depth.DepthEnable = FALSE;
    depth.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    depth.StencilEnable = FALSE;
    if (FAILED(device->CreateDepthStencilState(&depth, &g_depthState)))
    {
        return false;
    }

    D3D11_RASTERIZER_DESC rasteriser = {};
    rasteriser.FillMode = D3D11_FILL_SOLID;
    rasteriser.CullMode = D3D11_CULL_NONE;
    rasteriser.DepthClipEnable = FALSE;
    if (FAILED(device->CreateRasterizerState(&rasteriser, &g_rasteriserState)))
    {
        return false;
    }

    D3D11_BUFFER_DESC constants = {};
    constants.ByteWidth = sizeof(float) * 4;
    constants.Usage = D3D11_USAGE_DYNAMIC;
    constants.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    constants.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    return SUCCEEDED(device->CreateBuffer(&constants, nullptr, &g_constants));
}

bool EnsureBackBufferView(const RenderTarget& target)
{
    if (g_backBufferView)
    {
        return true;
    }

    ID3D11Texture2D* backBuffer = nullptr;
    if (FAILED(target.swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuffer))))
    {
        return false;
    }
    const HRESULT hr = target.device->CreateRenderTargetView(backBuffer, nullptr, &g_backBufferView);
    backBuffer->Release();
    return SUCCEEDED(hr);
}
}

void EnableDepthView(bool enabled)
{
    g_enabled = enabled;
}

bool DepthViewEnabled()
{
    return g_enabled;
}

bool DrawDepthView(const RenderTarget& target)
{
    ++g_calledTimes;
    if (!g_enabled || !target.device || !target.context || !target.swapChain)
    {
        ++g_noTarget;
        return false;
    }

    if (target.device != g_resourceDevice)
    {
        const bool hadDevice = g_resourceDevice != nullptr;
        ReleaseDepthViewResources();
        if (hadDevice)
        {
            ForgetDepthSurfaces();
        }
        g_resourceDevice = target.device;
        g_resourcesFailed = false;
        g_reportedFirstFrame = false;
    }

    if (g_resourcesFailed)
    {
        ++g_resourcesUnavailable;
        return false;
    }

    if (!g_vertexShader && !CreateResources(target.device))
    {
        g_resourcesFailed = true;
        VF_LOG_ERROR("mop: the depth view could not create its Direct3D resources");
        ReleaseDepthViewResources();
        return false;
    }

    const SceneDepthChoice* chosen = ChooseSceneDepth(target.device, target.width, target.height);
    DepthSurface fallback;
    const DepthSurface* depth = nullptr;

    if (chosen && chosen->view)
    {
        fallback.view = chosen->view;
        fallback.width = chosen->width;
        fallback.height = chosen->height;
        fallback.sampleCount = chosen->sampleCount;
        depth = &fallback;
    }
    else
    {
        depth = SceneDepth(target.device, target.width, target.height);
    }

    if (!depth || !depth->view)
    {
        ++g_noDepth;
        return false;
    }

    if (!EnsureBackBufferView(target))
    {
        ++g_noBackBuffer;
        return false;
    }

    ++g_drewTimes;

    ID3D11DeviceContext* context = target.context;
    PipelineState state;
    SavePipelineState(context, state);

    D3D11_VIEWPORT viewport = {};
    viewport.Width = static_cast<FLOAT>(target.width);
    viewport.Height = static_cast<FLOAT>(target.height);
    viewport.MaxDepth = 1.0f;

    D3D11_MAPPED_SUBRESOURCE mapped = {};
    if (SUCCEEDED(context->Map(g_constants, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
    {
        const float size[4] = {static_cast<float>(depth->width), static_cast<float>(depth->height), 0.0f, 0.0f};
        memcpy(mapped.pData, size, sizeof(size));
        context->Unmap(g_constants, 0);
    }

    ID3D11ShaderResourceView* depthView = depth->view;
    ID3D11ShaderResourceView* const noResource[1] = {nullptr};

    context->OMSetRenderTargets(1, &g_backBufferView, nullptr);
    context->RSSetViewports(1, &viewport);
    context->RSSetState(g_rasteriserState);
    context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    context->OMSetDepthStencilState(g_depthState, 0);
    context->IASetInputLayout(nullptr);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->IASetIndexBuffer(nullptr, DXGI_FORMAT_UNKNOWN, 0);
    context->VSSetShader(g_vertexShader, nullptr, 0);
    context->PSSetShader(depth->sampleCount > 1 ? g_multiSample : g_singleSample, nullptr, 0);
    context->GSSetShader(nullptr, nullptr, 0);
    context->HSSetShader(nullptr, nullptr, 0);
    context->DSSetShader(nullptr, nullptr, 0);
    context->PSSetConstantBuffers(0, 1, &g_constants);
    context->PSSetShaderResources(0, 1, &depthView);
    context->Draw(3, 0);
    context->PSSetShaderResources(0, 1, noResource);

    RestorePipelineState(context, state);

    const bool fromSnapshot = chosen && chosen->fromSnapshot;
    if (!g_reportedFirstFrame || depthView != g_reportedSource || fromSnapshot != g_reportedFromSnapshot)
    {
        g_reportedFirstFrame = true;
        g_reportedSource = depthView;
        g_reportedFromSnapshot = fromSnapshot;
        VF_LOG_INFO("mop: the depth view is drawing a %ux%u depth buffer with %u sample(s), %s",
                    depth->width, depth->height, depth->sampleCount,
                    chosen ? (fromSnapshot ? "a copy taken before the clear" : "the live buffer")
                           : "found by size");
    }
    return true;
}

void ReportDepthViewTally()
{
    VF_LOG_INFO("mop:   depth view asked %u time(s), drew %u, no target %u, resources unavailable %u, "
                "no depth %u, no back buffer %u",
                g_calledTimes, g_drewTimes, g_noTarget, g_resourcesUnavailable, g_noDepth, g_noBackBuffer);
}

void ReleaseDepthViewResources()
{
    SafeRelease(g_backBufferView);
    SafeRelease(g_constants);
    SafeRelease(g_rasteriserState);
    SafeRelease(g_depthState);
    SafeRelease(g_multiSample);
    SafeRelease(g_singleSample);
    SafeRelease(g_vertexShader);
}
}
