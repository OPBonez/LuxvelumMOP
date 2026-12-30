#include "water_depth.h"

#include "depth_selection.h"
#include "../log.h"

#include "shaders/mp_water_depth.h"

namespace mop
{
namespace
{
constexpr UINT kTargets = D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT;

ID3D11Device* g_device = nullptr;
bool g_failed = false;
D3D11_TEXTURE2D_DESC g_shape = {};
ID3D11Texture2D* g_texture = nullptr;
ID3D11DepthStencilView* g_target = nullptr;
ID3D11ShaderResourceView* g_view = nullptr;
ID3D11PixelShader* g_mergeShader = nullptr;
ID3D11DepthStencilState* g_mergeState = nullptr;

ID3D11DepthStencilState* g_clientState = nullptr;
ID3D11DepthStencilState* g_writingState = nullptr;
ID3D11DepthStencilView* g_clientTarget = nullptr;
bool g_bound = false;
bool g_filled = false;
bool g_merged = false;
WaterDepthTally g_tally;

template <typename T>
void SafeRelease(T*& object)
{
    if (object)
    {
        object->Release();
        object = nullptr;
    }
}

void ReleaseTexture()
{
    SafeRelease(g_view);
    SafeRelease(g_target);
    SafeRelease(g_texture);
    g_shape = {};
    g_filled = false;
}

bool SameShape(const D3D11_TEXTURE2D_DESC& left, const D3D11_TEXTURE2D_DESC& right)
{
    return left.Width == right.Width && left.Height == right.Height && left.Format == right.Format;
}

bool EnsureDevice(ID3D11DeviceContext* context)
{
    ID3D11Device* device = nullptr;
    context->GetDevice(&device);
    device->Release();
    if (device == g_device)
    {
        return !g_failed;
    }
    ReleaseWaterDepth();
    g_device = device;
    D3D11_DEPTH_STENCIL_DESC nearer = {};
    nearer.DepthEnable = TRUE;
    nearer.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    nearer.DepthFunc = D3D11_COMPARISON_LESS;
    g_failed = FAILED(device->CreatePixelShader(g_mp_water_depth, sizeof(g_mp_water_depth), nullptr, &g_mergeShader)) ||
               FAILED(device->CreateDepthStencilState(&nearer, &g_mergeState));
    if (g_failed)
    {
        VF_LOG_ERROR("mop: the water's depth could not create its Direct3D resources");
    }
    return !g_failed;
}

bool EnsureTexture(ID3D11Texture2D* source, ID3D11DepthStencilView* sourceTarget)
{
    D3D11_TEXTURE2D_DESC shape = {};
    source->GetDesc(&shape);
    if (g_view && SameShape(shape, g_shape))
    {
        return true;
    }
    ReleaseTexture();
    D3D11_SHADER_RESOURCE_VIEW_DESC reading = {};
    reading.Format = ShaderFormatFor(shape.Format);
    reading.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    reading.Texture2D.MipLevels = 1;
    if (reading.Format == DXGI_FORMAT_UNKNOWN || shape.SampleDesc.Count != 1 || shape.MipLevels != 1 ||
        shape.ArraySize != 1)
    {
        return false;
    }
    D3D11_DEPTH_STENCIL_VIEW_DESC writing = {};
    sourceTarget->GetDesc(&writing);
    writing.Flags = 0;
    D3D11_TEXTURE2D_DESC own = shape;
    own.Usage = D3D11_USAGE_DEFAULT;
    own.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
    own.CPUAccessFlags = 0;
    own.MiscFlags = 0;
    if (FAILED(g_device->CreateTexture2D(&own, nullptr, &g_texture)) ||
        FAILED(g_device->CreateDepthStencilView(g_texture, &writing, &g_target)) ||
        FAILED(g_device->CreateShaderResourceView(g_texture, &reading, &g_view)))
    {
        g_failed = true;
        ReleaseTexture();
        VF_LOG_ERROR("mop: the water's depth texture could not be made, %ux%u format %d", shape.Width, shape.Height,
                     static_cast<int>(shape.Format));
        return false;
    }
    g_shape = shape;
    VF_LOG_INFO("mop: the water's depth is kept in a texture of %ux%u format %d", shape.Width, shape.Height,
                static_cast<int>(shape.Format));
    return true;
}

bool WritingStateFor(ID3D11DepthStencilState* state)
{
    if (state == g_clientState && g_writingState)
    {
        return true;
    }
    D3D11_DEPTH_STENCIL_DESC testing = {};
    state->GetDesc(&testing);
    if (!testing.DepthEnable)
    {
        return false;
    }
    testing.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    ID3D11DepthStencilState* writing = nullptr;
    if (FAILED(g_device->CreateDepthStencilState(&testing, &writing)))
    {
        return false;
    }
    SafeRelease(g_clientState);
    SafeRelease(g_writingState);
    g_clientState = state;
    g_clientState->AddRef();
    g_writingState = writing;
    return true;
}

void BindTargets(ID3D11DeviceContext* context, ID3D11RenderTargetView* const* colours, ID3D11DepthStencilView* depth)
{
    SuspendDepthSelection(true);
    context->OMSetRenderTargets(kTargets, colours, depth);
    SuspendDepthSelection(false);
}

bool KeepWritingDepth(ID3D11DeviceContext* context)
{
    ID3D11DepthStencilState* state = nullptr;
    UINT reference = 0;
    context->OMGetDepthStencilState(&state, &reference);
    const bool already = state && state == g_writingState;
    const bool possible = already || (state && WritingStateFor(state));
    if (possible && !already)
    {
        context->OMSetDepthStencilState(g_writingState, reference);
    }
    SafeRelease(state);
    return possible;
}

void BindWaterTarget(ID3D11DeviceContext* context)
{
    ID3D11RenderTargetView* colours[kTargets] = {};
    ID3D11DepthStencilView* depth = nullptr;
    context->OMGetRenderTargets(kTargets, colours, &depth);
    ID3D11Texture2D* source = SceneTextureOf(depth);
    if (source && EnsureTexture(source, depth) && KeepWritingDepth(context))
    {
        if (!g_filled)
        {
            context->CopyResource(g_texture, source);
            g_filled = true;
        }
        BindTargets(context, colours, g_target);
        SafeRelease(g_clientTarget);
        g_clientTarget = depth;
        g_clientTarget->AddRef();
        g_bound = true;
    }
    else
    {
        ++g_tally.refusals;
    }
    SafeRelease(source);
    SafeRelease(depth);
    for (ID3D11RenderTargetView*& colour : colours)
    {
        SafeRelease(colour);
    }
}
}

void BeginWaterDraw(ID3D11DeviceContext* context)
{
    if (g_bound)
    {
        KeepWritingDepth(context);
    }
    else if (EnsureDevice(context) && !g_merged)
    {
        BindWaterTarget(context);
    }
}

void EndWaterDraws(ID3D11DeviceContext* context)
{
    if (!g_bound)
    {
        return;
    }
    g_bound = false;
    ID3D11RenderTargetView* colours[kTargets] = {};
    ID3D11DepthStencilView* depth = nullptr;
    context->OMGetRenderTargets(kTargets, colours, &depth);
    if (depth == g_target)
    {
        BindTargets(context, colours, g_clientTarget);
    }
    ID3D11DepthStencilState* state = nullptr;
    UINT reference = 0;
    context->OMGetDepthStencilState(&state, &reference);
    if (state == g_writingState)
    {
        context->OMSetDepthStencilState(g_clientState, reference);
    }
    SafeRelease(state);
    SafeRelease(depth);
    SafeRelease(g_clientTarget);
    for (ID3D11RenderTargetView*& colour : colours)
    {
        SafeRelease(colour);
    }
}

ID3D11ShaderResourceView* SceneDepthWithWater(ID3D11DeviceContext* context, ID3D11ShaderResourceView* sceneDepth)
{
    if (!g_filled || g_merged || g_failed)
    {
        return sceneDepth;
    }
    D3D11_VIEWPORT viewport = {};
    viewport.Width = static_cast<FLOAT>(g_shape.Width);
    viewport.Height = static_cast<FLOAT>(g_shape.Height);
    viewport.MaxDepth = 1.0f;
    ID3D11ShaderResourceView* const none = nullptr;
    context->OMSetRenderTargets(0, nullptr, g_target);
    context->OMSetDepthStencilState(g_mergeState, 0);
    context->RSSetViewports(1, &viewport);
    context->PSSetShader(g_mergeShader, nullptr, 0);
    context->PSSetShaderResources(0, 1, &sceneDepth);
    context->Draw(3, 0);
    context->PSSetShaderResources(0, 1, &none);
    context->OMSetRenderTargets(0, nullptr, nullptr);
    g_merged = true;
    ++g_tally.framesMerged;
    return g_view;
}

void FinishWaterDepthFrame()
{
    g_tally.framesDrawn += g_filled ? 1 : 0;
    g_filled = false;
    g_merged = false;
}

WaterDepthTally TakeWaterDepthTally()
{
    const WaterDepthTally tally = g_tally;
    g_tally = {};
    return tally;
}

void ReleaseWaterDepth()
{
    g_bound = false;
    ReleaseTexture();
    SafeRelease(g_clientTarget);
    SafeRelease(g_clientState);
    SafeRelease(g_writingState);
    SafeRelease(g_mergeShader);
    SafeRelease(g_mergeState);
    g_device = nullptr;
    g_failed = false;
}
}
