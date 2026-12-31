#include "world_grade.h"

#include "interface_start.h"
#include "pass_timer.h"
#include "pipeline_state.h"
#include "scene_texture.h"
#include "world_state.h"
#include "zone_fog.h"
#include "../log.h"
#include "../world_image.h"

#include "shaders/mp_fullscreen_vs.h"
#include "shaders/mp_world_grade.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace mop
{
namespace
{
constexpr ULONGLONG kReportSpacingMs = 10000;
constexpr float kNotedStrength = 0.05f;

struct GradeConstants
{
    float strength;
    float contrast;
    float brightness;
    float inverseGamma;
    float curve[kGradingCurveEntries];
};

static_assert(sizeof(GradeConstants) == 9 * sizeof(float[4]), "GradeConstants uploads as nine float4 registers");

WorldGradeSettings g_settings;
WorldImageAdjustment g_image;
ZoneGrading g_grading;
PassTimer g_timer;
ID3D11Device* g_device = nullptr;
ID3D11VertexShader* g_vertexShader = nullptr;
ID3D11PixelShader* g_shader = nullptr;
ID3D11Buffer* g_constants = nullptr;
ID3D11DepthStencilState* g_depthState = nullptr;
ID3D11RasterizerState* g_rasteriserState = nullptr;
ID3D11BlendState* g_blendState = nullptr;
bool g_shown = true;
bool g_failed = false;
bool g_reportedSamples = false;
float g_notedStrength = -1.0f;
unsigned g_frames = 0;
ULONGLONG g_nextReport = 0;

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
    D3D11_BUFFER_DESC constants = {};
    constants.ByteWidth = sizeof(GradeConstants);
    constants.Usage = D3D11_USAGE_DYNAMIC;
    constants.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    constants.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    D3D11_DEPTH_STENCIL_DESC depth = {};
    depth.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    D3D11_RASTERIZER_DESC rasteriser = {};
    rasteriser.FillMode = D3D11_FILL_SOLID;
    rasteriser.CullMode = D3D11_CULL_NONE;
    D3D11_BLEND_DESC blend = {};
    blend.RenderTarget[0].RenderTargetWriteMask =
        D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
    return SUCCEEDED(device->CreateVertexShader(g_mp_fullscreen_vs, sizeof(g_mp_fullscreen_vs), nullptr,
                                                &g_vertexShader)) &&
           SUCCEEDED(device->CreatePixelShader(g_mp_world_grade, sizeof(g_mp_world_grade), nullptr, &g_shader)) &&
           SUCCEEDED(device->CreateBuffer(&constants, nullptr, &g_constants)) &&
           SUCCEEDED(device->CreateDepthStencilState(&depth, &g_depthState)) &&
           SUCCEEDED(device->CreateRasterizerState(&rasteriser, &g_rasteriserState)) &&
           SUCCEEDED(device->CreateBlendState(&blend, &g_blendState));
}

bool EnsureResources(ID3D11DeviceContext* context)
{
    ID3D11Device* device = nullptr;
    context->GetDevice(&device);
    device->Release();
    if (device != g_device)
    {
        ReleaseWorldGrade();
        g_device = device;
    }
    if (!g_failed && !g_vertexShader && !CreateResources(device))
    {
        ReleaseWorldGrade();
        g_device = device;
        g_failed = true;
        VF_LOG_ERROR("mop: the colour grading could not create its Direct3D resources");
    }
    return !g_failed;
}

bool SceneSize(ID3D11RenderTargetView* scene, D3D11_VIEWPORT& viewport)
{
    ID3D11Resource* resource = nullptr;
    scene->GetResource(&resource);
    D3D11_TEXTURE2D_DESC shape = {};
    static_cast<ID3D11Texture2D*>(resource)->GetDesc(&shape);
    resource->Release();
    viewport.Width = static_cast<FLOAT>(shape.Width);
    viewport.Height = static_cast<FLOAT>(shape.Height);
    viewport.MaxDepth = 1.0f;
    if (shape.SampleDesc.Count != 1 && !g_reportedSamples)
    {
        g_reportedSamples = true;
        VF_LOG_ERROR("mop: no colour grading, the picture has %u samples a pixel", shape.SampleDesc.Count);
    }
    return shape.SampleDesc.Count == 1;
}

bool Upload(ID3D11DeviceContext* context, const GradeConstants& constants)
{
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    if (FAILED(context->Map(g_constants, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
    {
        return false;
    }
    std::memcpy(mapped.pData, &constants, sizeof(constants));
    context->Unmap(g_constants, 0);
    return true;
}

float CurveStrength(bool ghost)
{
    return ghost ? 0.0f : std::clamp(g_settings.curve, 0.0f, 1.0f) * g_grading.weight;
}

bool GradeWanted()
{
    return g_settings.curve > 0.0f || !IsNeutral(g_image);
}

void ReportGrade(float strength, bool ghost)
{
    ++g_frames;
    const ULONGLONG now = GetTickCount64();
    if (now < g_nextReport && std::fabs(strength - g_notedStrength) < kNotedStrength)
    {
        return;
    }
    g_nextReport = now + kReportSpacingMs;
    g_notedStrength = strength;
    unsigned measured = 0;
    const float milliseconds = g_timer.TakeMilliseconds(measured);
    VF_LOG_INFO("mop: colours graded in %u frame(s), curve at %.2f%s, 8/16/24 of 31 become %.2f/%.2f/%.2f, contrast "
                "%.2f brightness %.2f gamma %.2f; %.3f ms in %u measured",
                g_frames, strength, ghost ? " as a ghost" : "", g_grading.curve[8] * 31.0f,
                g_grading.curve[16] * 31.0f, g_grading.curve[24] * 31.0f, g_image.contrast, g_image.brightness,
                1.0f / g_image.inverseGamma, milliseconds, measured);
    g_frames = 0;
}

void Draw(ID3D11DeviceContext* context, ID3D11RenderTargetView* scene, ID3D11ShaderResourceView* copy,
          const D3D11_VIEWPORT& viewport)
{
    ID3D11ShaderResourceView* const none = nullptr;
    context->OMSetRenderTargets(1, &scene, nullptr);
    context->RSSetViewports(1, &viewport);
    context->RSSetState(g_rasteriserState);
    context->OMSetBlendState(g_blendState, nullptr, 0xFFFFFFFF);
    context->OMSetDepthStencilState(g_depthState, 0);
    context->IASetInputLayout(nullptr);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->IASetIndexBuffer(nullptr, DXGI_FORMAT_UNKNOWN, 0);
    context->VSSetShader(g_vertexShader, nullptr, 0);
    context->GSSetShader(nullptr, nullptr, 0);
    context->HSSetShader(nullptr, nullptr, 0);
    context->DSSetShader(nullptr, nullptr, 0);
    context->PSSetShader(g_shader, nullptr, 0);
    context->PSSetConstantBuffers(0, 1, &g_constants);
    context->PSSetShaderResources(0, 1, &copy);
    context->Draw(3, 0);
    context->PSSetShaderResources(0, 1, &none);
}
}

void UpdateWorldGrade(const WorldGradeSettings& settings)
{
    g_settings = settings;
    g_image = WorldImageFromSettings(std::clamp(settings.brightness, 0.0f, 1.0f),
                                     std::clamp(settings.contrast, 0.0f, 1.0f), settings.gamma);
    OnWorldFinished(GradeWanted() ? &DrawWorldGrade : nullptr);
}

void ConfigureWorldGrade(const WorldGradeSettings& settings)
{
    UpdateWorldGrade(settings);
    VF_LOG_INFO("mop: colour grading %s, curve %.2f, brightness %.2f, contrast %.2f, gamma %.2f",
                GradeWanted() ? "on" : "off", settings.curve, settings.brightness, settings.contrast, settings.gamma);
}

void DrawWorldGrade(ID3D11DeviceContext* context, ID3D11RenderTargetView* scene)
{
    D3D11_VIEWPORT viewport = {};
    if (!g_shown || !InWorld() || !SceneSize(scene, viewport) || !EnsureResources(context))
    {
        return;
    }
    ResolveZoneGrading(g_grading);
    const bool ghost = GhostEffectOn();
    GradeConstants constants = {};
    constants.strength = CurveStrength(ghost);
    constants.contrast = g_image.contrast;
    constants.brightness = g_image.brightness;
    constants.inverseGamma = g_image.inverseGamma;
    std::memcpy(constants.curve, g_grading.curve, sizeof(constants.curve));
    if ((constants.strength <= 0.0f && IsNeutral(g_image)) || !Upload(context, constants))
    {
        return;
    }
    PipelineState state;
    SavePipelineState(context, state);
    g_timer.Begin(context);
    ID3D11ShaderResourceView* const copy = CopyScene(context, scene);
    if (copy)
    {
        Draw(context, scene, copy, viewport);
    }
    g_timer.End(context);
    RestorePipelineState(context, state);
    if (copy)
    {
        ReportGrade(constants.strength, ghost);
    }
}

void SwitchWorldGrade()
{
    g_shown = !g_shown;
    VF_LOG_INFO("mop: colour grading switched %s", g_shown ? "on" : "off");
}

bool WorldGradeShown()
{
    return g_shown;
}

void ReleaseWorldGrade()
{
    g_timer.Release();
    SafeRelease(g_blendState);
    SafeRelease(g_rasteriserState);
    SafeRelease(g_depthState);
    SafeRelease(g_constants);
    SafeRelease(g_shader);
    SafeRelease(g_vertexShader);
    g_device = nullptr;
    g_failed = false;
}
}
