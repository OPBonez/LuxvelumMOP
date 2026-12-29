#include "stage_one_pass.h"

#include "../log.h"

#include "shaders/mp_fullscreen_vs.h"
#include "shaders/mp_stage_one.h"

namespace mop
{
namespace
{
constexpr UINT kShaderResourceSlots = 4;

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

struct SavedState
{
    UINT viewportCount = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    D3D11_VIEWPORT viewports[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE] = {};
    UINT scissorCount = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    D3D11_RECT scissors[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE] = {};
    ID3D11RasterizerState* rasteriser = nullptr;
    ID3D11BlendState* blend = nullptr;
    FLOAT blendFactor[4] = {};
    UINT sampleMask = 0;
    ID3D11DepthStencilState* depthStencil = nullptr;
    UINT stencilReference = 0;
    ID3D11RenderTargetView* renderTargets[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
    ID3D11DepthStencilView* depthView = nullptr;
    ID3D11VertexShader* vertexShader = nullptr;
    ID3D11PixelShader* pixelShader = nullptr;
    ID3D11GeometryShader* geometryShader = nullptr;
    ID3D11HullShader* hullShader = nullptr;
    ID3D11DomainShader* domainShader = nullptr;
    ID3D11Buffer* vertexConstants[1] = {};
    ID3D11Buffer* pixelConstants[1] = {};
    ID3D11ShaderResourceView* pixelResources[kShaderResourceSlots] = {};
    ID3D11InputLayout* inputLayout = nullptr;
    D3D11_PRIMITIVE_TOPOLOGY topology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    ID3D11Buffer* indexBuffer = nullptr;
    DXGI_FORMAT indexFormat = DXGI_FORMAT_UNKNOWN;
    UINT indexOffset = 0;
    ID3D11Buffer* vertexBuffers[1] = {};
    UINT vertexStrides[1] = {};
    UINT vertexOffsets[1] = {};
};

template <typename T>
void SafeRelease(T*& object)
{
    if (object)
    {
        object->Release();
        object = nullptr;
    }
}

void Save(ID3D11DeviceContext* context, SavedState& state)
{
    context->RSGetViewports(&state.viewportCount, state.viewports);
    context->RSGetScissorRects(&state.scissorCount, state.scissors);
    context->RSGetState(&state.rasteriser);
    context->OMGetBlendState(&state.blend, state.blendFactor, &state.sampleMask);
    context->OMGetDepthStencilState(&state.depthStencil, &state.stencilReference);
    context->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, state.renderTargets, &state.depthView);
    context->VSGetShader(&state.vertexShader, nullptr, nullptr);
    context->PSGetShader(&state.pixelShader, nullptr, nullptr);
    context->GSGetShader(&state.geometryShader, nullptr, nullptr);
    context->HSGetShader(&state.hullShader, nullptr, nullptr);
    context->DSGetShader(&state.domainShader, nullptr, nullptr);
    context->VSGetConstantBuffers(0, 1, state.vertexConstants);
    context->PSGetConstantBuffers(0, 1, state.pixelConstants);
    context->PSGetShaderResources(0, kShaderResourceSlots, state.pixelResources);
    context->IAGetInputLayout(&state.inputLayout);
    context->IAGetPrimitiveTopology(&state.topology);
    context->IAGetIndexBuffer(&state.indexBuffer, &state.indexFormat, &state.indexOffset);
    context->IAGetVertexBuffers(0, 1, state.vertexBuffers, state.vertexStrides, state.vertexOffsets);
}

void Restore(ID3D11DeviceContext* context, SavedState& state)
{
    context->RSSetViewports(state.viewportCount, state.viewports);
    context->RSSetScissorRects(state.scissorCount, state.scissors);
    context->RSSetState(state.rasteriser);
    context->OMSetBlendState(state.blend, state.blendFactor, state.sampleMask);
    context->OMSetDepthStencilState(state.depthStencil, state.stencilReference);
    context->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, state.renderTargets, state.depthView);
    context->VSSetShader(state.vertexShader, nullptr, 0);
    context->PSSetShader(state.pixelShader, nullptr, 0);
    context->GSSetShader(state.geometryShader, nullptr, 0);
    context->HSSetShader(state.hullShader, nullptr, 0);
    context->DSSetShader(state.domainShader, nullptr, 0);
    context->VSSetConstantBuffers(0, 1, state.vertexConstants);
    context->PSSetConstantBuffers(0, 1, state.pixelConstants);
    context->PSSetShaderResources(0, kShaderResourceSlots, state.pixelResources);
    context->IASetInputLayout(state.inputLayout);
    context->IASetPrimitiveTopology(state.topology);
    context->IASetIndexBuffer(state.indexBuffer, state.indexFormat, state.indexOffset);
    context->IASetVertexBuffers(0, 1, state.vertexBuffers, state.vertexStrides, state.vertexOffsets);

    SafeRelease(state.rasteriser);
    SafeRelease(state.blend);
    SafeRelease(state.depthStencil);
    for (auto& view : state.renderTargets)
    {
        SafeRelease(view);
    }
    SafeRelease(state.depthView);
    SafeRelease(state.vertexShader);
    SafeRelease(state.pixelShader);
    SafeRelease(state.geometryShader);
    SafeRelease(state.hullShader);
    SafeRelease(state.domainShader);
    SafeRelease(state.vertexConstants[0]);
    SafeRelease(state.pixelConstants[0]);
    for (auto& view : state.pixelResources)
    {
        SafeRelease(view);
    }
    SafeRelease(state.inputLayout);
    SafeRelease(state.indexBuffer);
    SafeRelease(state.vertexBuffers[0]);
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
    SavedState state;
    Save(context, state);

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

    Restore(context, state);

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
