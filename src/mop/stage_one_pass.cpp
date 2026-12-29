#include "stage_one_pass.h"

#include "pipeline_state.h"
#include "../log.h"

#include "shaders/mp_fullscreen_vs.h"
#include "shaders/mp_stage_one.h"

namespace mop
{
namespace
{
StageOneSettings g_settings;

ID3D11VertexShader* g_vertexShader = nullptr;
ID3D11PixelShader* g_pixelShader = nullptr;
ID3D11BlendState* g_blendState = nullptr;
ID3D11DepthStencilState* g_depthState = nullptr;
ID3D11RasterizerState* g_rasteriserState = nullptr;
ID3D11Buffer* g_constants = nullptr;
ID3D11RenderTargetView* g_backBufferView = nullptr;
ID3D11Device* g_resourceDevice = nullptr;
bool g_resourcesFailed = false;
bool g_reportedFirstFrame = false;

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
    if (FAILED(device->CreatePixelShader(g_mp_stage_one, sizeof(g_mp_stage_one), nullptr, &g_pixelShader)))
    {
        return false;
    }

    D3D11_BLEND_DESC blend = {};
    blend.RenderTarget[0].BlendEnable = TRUE;
    blend.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
    blend.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    blend.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    blend.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    blend.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    blend.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    blend.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (FAILED(device->CreateBlendState(&blend, &g_blendState)))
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
    if (FAILED(device->CreateBuffer(&constants, nullptr, &g_constants)))
    {
        return false;
    }
    return true;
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

void UploadTint(ID3D11DeviceContext* context)
{
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    if (FAILED(context->Map(g_constants, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
    {
        return;
    }
    memcpy(mapped.pData, g_settings.tint, sizeof(g_settings.tint));
    context->Unmap(g_constants, 0);
}
}

void ConfigureStageOnePass(const StageOneSettings& settings)
{
    g_settings = settings;
}

void DrawStageOnePass(const RenderTarget& target)
{
    if (!g_settings.enabled || !target.device || !target.context || !target.swapChain)
    {
        return;
    }

    if (target.device != g_resourceDevice)
    {
        ReleaseStageOneResources();
        g_resourceDevice = target.device;
        g_resourcesFailed = false;
        g_reportedFirstFrame = false;
        VF_LOG_INFO("mop: the Stage 1 pass is building its resources on device %p",
                    static_cast<void*>(target.device));
    }

    if (g_resourcesFailed)
    {
        return;
    }

    if (!g_vertexShader && !CreateResources(target.device))
    {
        g_resourcesFailed = true;
        VF_LOG_ERROR("mop: the Stage 1 pass could not create its Direct3D resources");
        ReleaseStageOneResources();
        return;
    }

    if (!EnsureBackBufferView(target))
    {
        return;
    }

    ID3D11DeviceContext* context = target.context;
    PipelineState state;
    SavePipelineState(context, state);

    D3D11_VIEWPORT viewport = {};
    viewport.Width = static_cast<FLOAT>(target.width);
    viewport.Height = static_cast<FLOAT>(target.height);
    viewport.MaxDepth = 1.0f;

    const FLOAT blendFactor[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    UploadTint(context);

    context->OMSetRenderTargets(1, &g_backBufferView, nullptr);
    context->RSSetViewports(1, &viewport);
    context->RSSetState(g_rasteriserState);
    context->OMSetBlendState(g_blendState, blendFactor, 0xFFFFFFFF);
    context->OMSetDepthStencilState(g_depthState, 0);
    context->IASetInputLayout(nullptr);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->IASetIndexBuffer(nullptr, DXGI_FORMAT_UNKNOWN, 0);
    context->VSSetShader(g_vertexShader, nullptr, 0);
    context->PSSetShader(g_pixelShader, nullptr, 0);
    context->GSSetShader(nullptr, nullptr, 0);
    context->HSSetShader(nullptr, nullptr, 0);
    context->DSSetShader(nullptr, nullptr, 0);
    context->PSSetConstantBuffers(0, 1, &g_constants);
    context->Draw(3, 0);

    RestorePipelineState(context, state);

    if (!g_reportedFirstFrame)
    {
        g_reportedFirstFrame = true;
        VF_LOG_INFO("mop: the Stage 1 pass drew its first frame over %ux%u", target.width, target.height);
    }
}

void ReleaseStageOneTargets()
{
    SafeRelease(g_backBufferView);
}

void ReleaseStageOneResources()
{
    ReleaseStageOneTargets();
    SafeRelease(g_constants);
    SafeRelease(g_rasteriserState);
    SafeRelease(g_depthState);
    SafeRelease(g_blendState);
    SafeRelease(g_pixelShader);
    SafeRelease(g_vertexShader);
}
}
