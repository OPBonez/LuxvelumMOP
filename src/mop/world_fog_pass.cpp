#include "world_fog_pass.h"

#include "depth_selection.h"
#include "frame_inputs.h"
#include "ground_level.h"
#include "pipeline_state.h"
#include "../log.h"

#include "shaders/mp_fullscreen_vs.h"
#include "shaders/mp_world_fog.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace mop
{
namespace
{
constexpr unsigned kFallbackFrames = 60;
constexpr float kLongestStep = 0.25f;
constexpr unsigned kTallyFrames = 1800;
constexpr float kColourSettleSeconds = 0.5f;

struct FogConstants
{
    float right[4];
    float up[4];
    float forward[4];
    float camera[4];
    float projection[4];
    float light[4];
    float colour[4];
    float screen[4];
    float layers[4];
    float ground[4];
};

WorldFogSettings g_settings;
bool g_shown = true;
bool g_keyHeld = false;
bool g_failed = false;
bool g_drawn = false;
bool g_reportedScene = false;
bool g_reportedFallback = false;
unsigned g_framesWithout = 0;
ULONGLONG g_lastDraw = 0;
bool g_colourStarted = false;
float g_colour[3] = {};
unsigned g_drawnFrames = 0;
unsigned g_withoutDepth = 0;
unsigned g_withoutInputs = 0;
ID3D11Device* g_resourceDevice = nullptr;
ID3D11VertexShader* g_vertexShader = nullptr;
ID3D11PixelShader* g_pixelShader = nullptr;
ID3D11DepthStencilState* g_depthState = nullptr;
ID3D11RasterizerState* g_rasteriserState = nullptr;
ID3D11BlendState* g_blendState = nullptr;
ID3D11Buffer* g_constants = nullptr;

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
    constants.ByteWidth = sizeof(FogConstants);
    constants.Usage = D3D11_USAGE_DYNAMIC;
    constants.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    constants.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

    return SUCCEEDED(device->CreateVertexShader(g_mp_fullscreen_vs, sizeof(g_mp_fullscreen_vs), nullptr,
                                                &g_vertexShader)) &&
           SUCCEEDED(device->CreatePixelShader(g_mp_world_fog, sizeof(g_mp_world_fog), nullptr, &g_pixelShader)) &&
           SUCCEEDED(device->CreateDepthStencilState(&depth, &g_depthState)) &&
           SUCCEEDED(device->CreateRasterizerState(&rasteriser, &g_rasteriserState)) &&
           SUCCEEDED(device->CreateBlendState(&blend, &g_blendState)) &&
           SUCCEEDED(device->CreateBuffer(&constants, nullptr, &g_constants));
}

bool EnsureResources(ID3D11DeviceContext* context)
{
    ID3D11Device* device = nullptr;
    context->GetDevice(&device);
    if (!device)
    {
        return false;
    }
    if (device != g_resourceDevice)
    {
        ReleaseResources();
        g_resourceDevice = device;
        g_failed = false;
    }
    if (!g_failed && !g_vertexShader && !CreateResources(device))
    {
        g_failed = true;
        ReleaseResources();
        VF_LOG_ERROR("mop: the fog could not create its Direct3D resources");
    }
    device->Release();
    return !g_failed;
}

bool SceneSize(ID3D11RenderTargetView* scene, unsigned& width, unsigned& height)
{
    ID3D11Resource* resource = nullptr;
    scene->GetResource(&resource);
    ID3D11Texture2D* texture = nullptr;
    if (resource)
    {
        resource->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&texture));
        resource->Release();
    }
    if (!texture)
    {
        return false;
    }
    D3D11_TEXTURE2D_DESC shape = {};
    texture->GetDesc(&shape);
    texture->Release();
    width = shape.Width;
    height = shape.Height;
    return shape.SampleDesc.Count == 1;
}

float SecondsSinceLastDraw()
{
    const ULONGLONG now = GetTickCount64();
    const float seconds = g_lastDraw == 0 ? 0.0f : static_cast<float>(now - g_lastDraw) / 1000.0f;
    g_lastDraw = now;
    return std::min(seconds, kLongestStep);
}

void SettleColour(const float* wanted, float seconds)
{
    const float share = g_colourStarted ? 1.0f - std::exp(-seconds / kColourSettleSeconds) : 1.0f;
    g_colourStarted = true;
    for (int channel = 0; channel < 3; ++channel)
    {
        g_colour[channel] += (wanted[channel] - g_colour[channel]) * share;
    }
}

FogConstants ConstantsFor(const FrameInputs& inputs, unsigned width, unsigned height)
{
    const float seconds = SecondsSinceLastDraw();
    SettleColour(inputs.nearFogColour, seconds);
    FogConstants constants = {};
    for (int axis = 0; axis < 3; ++axis)
    {
        constants.right[axis] = inputs.view[axis][0];
        constants.up[axis] = inputs.view[axis][1];
        constants.forward[axis] = inputs.view[axis][2];
        constants.camera[axis] = inputs.camera[axis];
        constants.light[axis] = inputs.lightDirection[axis];
        constants.colour[axis] = g_colour[axis];
    }
    constants.light[3] = g_settings.lightGlow;
    constants.projection[0] = inputs.projection[0][0];
    constants.projection[1] = inputs.projection[1][1];
    constants.projection[2] = inputs.projection[2][2];
    constants.projection[3] = inputs.projection[3][2];
    const DepthRange range = WorldDepthRange();
    constants.screen[0] = static_cast<float>(width);
    constants.screen[1] = static_cast<float>(height);
    constants.screen[2] = range.nearest;
    constants.screen[3] = range.farthest;
    constants.layers[0] = g_settings.mist;
    constants.layers[1] = std::max(g_settings.mistHeight, 1.0f);
    constants.layers[2] = g_settings.haze;
    constants.layers[3] = std::max(g_settings.hazeHeight, 1.0f);
    constants.ground[0] = GroundLevel(inputs.camera[2], seconds);
    constants.ground[1] = inputs.projection[3][2] / (1.0f - inputs.projection[2][2]);
    return constants;
}

void PollToggle(HWND window)
{
    const bool held = GetForegroundWindow() == window && (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0 &&
                      (GetAsyncKeyState(VK_F11) & 0x8000) != 0;
    if (held && !g_keyHeld)
    {
        g_shown = !g_shown;
        VF_LOG_INFO("mop: fog switched %s with Ctrl+F11", g_shown ? "on" : "off");
    }
    g_keyHeld = held;
}
}

void ConfigureWorldFog(const WorldFogSettings& settings)
{
    g_settings = settings;
}

bool WorldFogEnabled()
{
    return g_settings.enabled;
}

void DrawWorldFog(ID3D11DeviceContext* context, ID3D11RenderTargetView* scene)
{
    unsigned width = 0;
    unsigned height = 0;
    if (!g_settings.enabled || g_drawn || !scene || !SceneSize(scene, width, height))
    {
        return;
    }
    const SceneDepthChoice* depth = ChooseSceneDepth(width, height);
    const FrameInputs* inputs = InputsForSceneDepth();
    if (!depth || depth->sampleCount != 1)
    {
        ++g_withoutDepth;
        return;
    }
    if (!inputs)
    {
        ++g_withoutInputs;
        return;
    }
    if (!EnsureResources(context))
    {
        return;
    }
    g_drawn = true;
    ++g_drawnFrames;
    if (!g_shown)
    {
        return;
    }

    const FogConstants constants = ConstantsFor(*inputs, width, height);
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
    viewport.Width = static_cast<FLOAT>(width);
    viewport.Height = static_cast<FLOAT>(height);
    viewport.MaxDepth = 1.0f;
    ID3D11ShaderResourceView* depthView = depth->view;
    ID3D11ShaderResourceView* const noResource[1] = {nullptr};

    context->OMSetRenderTargets(1, &scene, nullptr);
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
}

void FinishFogFrame(ID3D11DeviceContext* context, IDXGISwapChain* swapChain, HWND window)
{
    if (!g_settings.enabled || !context || !swapChain)
    {
        return;
    }
    PollToggle(window);
    if (g_drawnFrames + g_withoutDepth + g_withoutInputs >= kTallyFrames)
    {
        VF_LOG_INFO("mop: fog ready in %u frame(s), refused for want of depth in %u and of a camera in %u",
                    g_drawnFrames, g_withoutDepth, g_withoutInputs);
        g_drawnFrames = 0;
        g_withoutDepth = 0;
        g_withoutInputs = 0;
    }

    if (g_drawn)
    {
        g_framesWithout = 0;
        if (!g_reportedScene)
        {
            g_reportedScene = true;
            VF_LOG_INFO("mop: the fog drew into the scene, before the interface");
        }
    }
    else if (SceneDepthIsClearedEarly() && ++g_framesWithout > kFallbackFrames)
    {
        ID3D11Device* device = nullptr;
        context->GetDevice(&device);
        ID3D11Texture2D* backBuffer = nullptr;
        ID3D11RenderTargetView* view = nullptr;
        if (device && SUCCEEDED(swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D),
                                                     reinterpret_cast<void**>(&backBuffer))))
        {
            device->CreateRenderTargetView(backBuffer, nullptr, &view);
        }
        if (view)
        {
            DrawWorldFog(context, view);
        }
        SafeRelease(view);
        SafeRelease(backBuffer);
        SafeRelease(device);
        if (g_drawn && !g_reportedFallback)
        {
            g_reportedFallback = true;
            VF_LOG_INFO("mop: no moment before the interface was found, the fog draws at Present and covers it");
        }
    }
    g_drawn = false;
}
}
