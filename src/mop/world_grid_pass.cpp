#include "world_grid_pass.h"

#include "depth_selection.h"
#include "frame_inputs.h"
#include "pipeline_state.h"
#include "../log.h"

#include "shaders/mp_fullscreen_vs.h"
#include "shaders/mp_world_grid.h"

#include <cstring>

namespace mop
{
namespace
{
struct GridConstants
{
    float right[4];
    float up[4];
    float forward[4];
    float camera[4];
    float projection[4];
    float light[4];
    float nearFogColour[4];
    float farFogColour[4];
    float screen[4];
};

bool g_enabled = false;
bool g_failed = false;
bool g_reported = false;
ID3D11Device* g_resourceDevice = nullptr;
ID3D11VertexShader* g_vertexShader = nullptr;
ID3D11PixelShader* g_pixelShader = nullptr;
ID3D11DepthStencilState* g_depthState = nullptr;
ID3D11RasterizerState* g_rasteriserState = nullptr;
ID3D11BlendState* g_blendState = nullptr;
ID3D11Buffer* g_constants = nullptr;
ID3D11RenderTargetView* g_backBufferView = nullptr;

template <typename T>
void SafeRelease(T*& object)
{
    if (object)
    {
        object->Release();
        object = nullptr;
    }
}

void ReleaseResources()
{
    SafeRelease(g_backBufferView);
    SafeRelease(g_constants);
    SafeRelease(g_blendState);
    SafeRelease(g_rasteriserState);
    SafeRelease(g_depthState);
    SafeRelease(g_pixelShader);
    SafeRelease(g_vertexShader);
}

bool CreateResources(ID3D11Device* device)
{
    D3D11_DEPTH_STENCIL_DESC depth = {};
    depth.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    D3D11_RASTERIZER_DESC rasteriser = {};
    rasteriser.FillMode = D3D11_FILL_SOLID;
    rasteriser.CullMode = D3D11_CULL_NONE;
    D3D11_BLEND_DESC blend = {};
    blend.RenderTarget[0].BlendEnable = TRUE;
    blend.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
    blend.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    blend.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    blend.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO;
    blend.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
    blend.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    blend.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    D3D11_BUFFER_DESC constants = {};
    constants.ByteWidth = sizeof(GridConstants);
    constants.Usage = D3D11_USAGE_DYNAMIC;
    constants.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    constants.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

    return SUCCEEDED(device->CreateVertexShader(g_mp_fullscreen_vs, sizeof(g_mp_fullscreen_vs), nullptr,
                                                &g_vertexShader)) &&
           SUCCEEDED(device->CreatePixelShader(g_mp_world_grid, sizeof(g_mp_world_grid), nullptr, &g_pixelShader)) &&
           SUCCEEDED(device->CreateDepthStencilState(&depth, &g_depthState)) &&
           SUCCEEDED(device->CreateRasterizerState(&rasteriser, &g_rasteriserState)) &&
           SUCCEEDED(device->CreateBlendState(&blend, &g_blendState)) &&
           SUCCEEDED(device->CreateBuffer(&constants, nullptr, &g_constants));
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

GridConstants ConstantsFor(const FrameInputs& inputs, const RenderTarget& target)
{
    GridConstants constants = {};
    for (int axis = 0; axis < 3; ++axis)
    {
        constants.right[axis] = inputs.view[axis][0];
        constants.up[axis] = inputs.view[axis][1];
        constants.forward[axis] = inputs.view[axis][2];
        constants.camera[axis] = inputs.camera[axis];
        constants.light[axis] = inputs.lightDirection[axis];
        constants.nearFogColour[axis] = inputs.nearFogColour[axis];
        constants.farFogColour[axis] = inputs.farFogColour[axis];
    }
    constants.projection[0] = inputs.projection[0][0];
    constants.projection[1] = inputs.projection[1][1];
    constants.projection[2] = inputs.projection[2][2];
    constants.projection[3] = inputs.projection[3][2];
    constants.screen[0] = static_cast<float>(target.width);
    constants.screen[1] = static_cast<float>(target.height);
    const DepthRange range = WorldDepthRange();
    constants.screen[2] = range.nearest;
    constants.screen[3] = range.farthest;
    return constants;
}
}

void EnableWorldGrid(bool enabled)
{
    g_enabled = enabled;
}

bool WorldGridEnabled()
{
    return g_enabled;
}

void DrawWorldGrid(const RenderTarget& target)
{
    if (!g_enabled || !target.device || !target.context || !target.swapChain)
    {
        return;
    }
    if (target.device != g_resourceDevice)
    {
        ReleaseResources();
        g_resourceDevice = target.device;
        g_failed = false;
    }
    if (g_failed)
    {
        return;
    }
    if (!g_vertexShader && !CreateResources(target.device))
    {
        g_failed = true;
        ReleaseResources();
        VF_LOG_ERROR("mop: the world grid could not create its Direct3D resources");
        return;
    }

    const SceneDepthChoice* depth = ChooseSceneDepth(target.width, target.height);
    const FrameInputs* inputs = InputsForSceneDepth();
    if (!depth || depth->sampleCount != 1 || !inputs || !EnsureBackBufferView(target))
    {
        return;
    }

    ID3D11DeviceContext* context = target.context;
    const GridConstants constants = ConstantsFor(*inputs, target);
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    if (FAILED(context->Map(g_constants, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
    {
        return;
    }
    std::memcpy(mapped.pData, &constants, sizeof(constants));
    context->Unmap(g_constants, 0);

    PipelineState state;
    SavePipelineState(context, state);

    D3D11_VIEWPORT viewport = {};
    viewport.Width = static_cast<FLOAT>(target.width);
    viewport.Height = static_cast<FLOAT>(target.height);
    viewport.MaxDepth = 1.0f;
    ID3D11ShaderResourceView* depthView = depth->view;
    ID3D11ShaderResourceView* const noResource[1] = {nullptr};

    context->OMSetRenderTargets(1, &g_backBufferView, nullptr);
    context->RSSetViewports(1, &viewport);
    context->RSSetState(g_rasteriserState);
    context->OMSetBlendState(g_blendState, nullptr, 0xFFFFFFFF);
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
    context->PSSetShaderResources(0, 1, &depthView);
    context->Draw(3, 0);
    context->PSSetShaderResources(0, 1, noResource);
    RestorePipelineState(context, state);

    if (!g_reported)
    {
        g_reported = true;
        VF_LOG_INFO("mop: the world grid drew its first frame");
    }
}

void ReleaseWorldGridTargets()
{
    SafeRelease(g_backBufferView);
}
}
