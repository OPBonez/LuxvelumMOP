#include "water_surface.h"

#include "client_shaders.h"
#include "depth_selection.h"
#include "interface_start.h"
#include "vtable_hook.h"
#include "water_depth.h"
#include "water_look.h"
#include "water_survey.h"
#include "world_fog_pass.h"
#include "../log.h"

#include "shaders/mp_water_surface_12.h"
#include "shaders/mp_water_surface_13.h"
#include "shaders/mp_water_surface_14.h"
#include "shaders/mp_water_surface_15.h"
#include "shaders/mp_water_surface_16.h"
#include "shaders/mp_water_surface_17.h"
#include "shaders/mp_water_test_above.h"
#include "shaders/mp_water_test_below.h"
#include "shaders/mp_water_test_fog.h"

#include <cstdio>
#include <string>

namespace mop
{
namespace
{
constexpr size_t kPSSetShaderSlot = 9;
constexpr size_t kSetTopologySlot = 24;
constexpr unsigned kReportFrames = 1800;
constexpr unsigned kMostVariants = 32;
constexpr unsigned kFirstOwnVariant = 12;
constexpr unsigned kOwnVariants = 6;

enum class WaterView
{
    Own,
    Client,
    Test
};

using SetPixelShaderFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11PixelShader*,
                                                  ID3D11ClassInstance* const*, UINT);
using SetTopologyFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, D3D11_PRIMITIVE_TOPOLOGY);

struct ShaderCode
{
    WaterShader kind;
    const void* bytes;
    size_t size;
};

constexpr ShaderCode kTestShaders[] = {
    {WaterShader::FromAbove, g_mp_water_test_above, sizeof(g_mp_water_test_above)},
    {WaterShader::FromBelow, g_mp_water_test_below, sizeof(g_mp_water_test_below)},
    {WaterShader::FogFromAbove, g_mp_water_test_fog, sizeof(g_mp_water_test_fog)},
};

struct OwnShaderCode
{
    const void* bytes;
    size_t size;
};

constexpr OwnShaderCode kOwnShaders[kOwnVariants] = {
    {g_mp_water_surface_12, sizeof(g_mp_water_surface_12)},
    {g_mp_water_surface_13, sizeof(g_mp_water_surface_13)},
    {g_mp_water_surface_14, sizeof(g_mp_water_surface_14)},
    {g_mp_water_surface_15, sizeof(g_mp_water_surface_15)},
    {g_mp_water_surface_16, sizeof(g_mp_water_surface_16)},
    {g_mp_water_surface_17, sizeof(g_mp_water_surface_17)},
};

SetPixelShaderFn g_realSetPixelShader = nullptr;
SetTopologyFn g_realSetTopology = nullptr;
WaterShaderChoice g_drawing;
ID3D11Device* g_device = nullptr;
ID3D11PixelShader* g_testShaders[kWaterShaderKinds] = {};
ID3D11PixelShader* g_ownShaders[kOwnVariants] = {};
bool g_failed = false;
WaterView g_view = WaterView::Own;
bool g_ownDrawn = false;
bool g_waterThisFrame = false;
unsigned g_frames = 0;
unsigned g_framesWithWater = 0;
unsigned g_replaced = 0;
unsigned g_renewals = 0;
unsigned g_uses[kWaterShaderKinds][kMostVariants] = {};

void ReleaseShaders()
{
    for (ID3D11PixelShader*& shader : g_testShaders)
    {
        if (shader)
        {
            shader->Release();
            shader = nullptr;
        }
    }
    for (ID3D11PixelShader*& shader : g_ownShaders)
    {
        if (shader)
        {
            shader->Release();
            shader = nullptr;
        }
    }
}

bool EnsureShaders(ID3D11DeviceContext* context)
{
    ID3D11Device* device = nullptr;
    context->GetDevice(&device);
    device->Release();
    if (device == g_device)
    {
        return !g_failed;
    }
    ReleaseShaders();
    g_device = device;
    g_failed = false;
    for (const ShaderCode& code : kTestShaders)
    {
        const HRESULT hr =
            device->CreatePixelShader(code.bytes, code.size, nullptr, &g_testShaders[static_cast<int>(code.kind)]);
        if (FAILED(hr))
        {
            VF_LOG_ERROR("mop: the test shader for water %s could not be made, hr 0x%08X", NameOf(code.kind),
                         static_cast<unsigned>(hr));
            g_failed = true;
        }
    }
    for (unsigned variant = 0; variant < kOwnVariants; ++variant)
    {
        const HRESULT hr = device->CreatePixelShader(kOwnShaders[variant].bytes, kOwnShaders[variant].size, nullptr,
                                                     &g_ownShaders[variant]);
        if (FAILED(hr))
        {
            VF_LOG_ERROR("mop: our water shader %u could not be made, hr 0x%08X", variant + kFirstOwnVariant,
                         static_cast<unsigned>(hr));
            g_failed = true;
        }
    }
    return !g_failed;
}

ID3D11PixelShader* ReplacementFor(ID3D11DeviceContext* context, const WaterShaderChoice& choice)
{
    if (g_view == WaterView::Client || !EnsureShaders(context))
    {
        return nullptr;
    }
    if (g_view == WaterView::Test)
    {
        return g_testShaders[static_cast<int>(choice.kind)];
    }
    const bool ours = choice.kind == WaterShader::FromAbove && choice.variant >= kFirstOwnVariant &&
                      choice.variant < kFirstOwnVariant + kOwnVariants && WorldFogEnabled() && WaterLookReady(context);
    g_ownDrawn = ours;
    return ours ? g_ownShaders[choice.variant - kFirstOwnVariant] : nullptr;
}

void STDMETHODCALLTYPE SetTopologyWrapper(ID3D11DeviceContext* context, D3D11_PRIMITIVE_TOPOLOGY topology)
{
    const SetTopologyFn real = g_realSetTopology;
    if (g_drawing.kind != WaterShader::None && !DepthSelectionSuspended())
    {
        SurveyWaterDraw(context, g_drawing);
        if (g_drawing.kind == WaterShader::FromAbove && WorldFogEnabled())
        {
            BeginWaterDraw(context);
        }
        if (g_ownDrawn)
        {
            BindWaterLook(context);
        }
    }
    real(context, topology);
}

void WatchWaterDraws(ID3D11DeviceContext* context)
{
    if (AwaitingInterface())
    {
        return;
    }
    void* original = reinterpret_cast<void*>(g_realSetTopology);
    if (RenewVtableSlot(context, kSetTopologySlot, reinterpret_cast<void*>(&SetTopologyWrapper), original))
    {
        g_realSetTopology = reinterpret_cast<SetTopologyFn>(original);
        ++g_renewals;
    }
}

void STDMETHODCALLTYPE SetPixelShaderWrapper(ID3D11DeviceContext* context, ID3D11PixelShader* shader,
                                             ID3D11ClassInstance* const* instances, UINT instanceCount)
{
    const SetPixelShaderFn real = g_realSetPixelShader;
    if (DepthSelectionSuspended())
    {
        real(context, shader, instances, instanceCount);
        return;
    }
    EndWaterDraws(context);
    const WaterShaderChoice choice = WaterShaderInUse(shader);
    g_drawing = choice;
    g_ownDrawn = false;
    if (choice.kind == WaterShader::None)
    {
        real(context, shader, instances, instanceCount);
        return;
    }
    g_waterThisFrame = true;
    if (choice.variant < kMostVariants)
    {
        ++g_uses[static_cast<int>(choice.kind)][choice.variant];
    }
    WatchWaterDraws(context);
    ID3D11PixelShader* replacement = ReplacementFor(context, choice);
    if (replacement)
    {
        ++g_replaced;
    }
    real(context, replacement ? replacement : shader, replacement ? nullptr : instances,
         replacement ? 0 : instanceCount);
}

void Report()
{
    std::string uses;
    for (int kind = 0; kind < kWaterShaderKinds; ++kind)
    {
        for (unsigned variant = 0; variant < kMostVariants; ++variant)
        {
            if (g_uses[kind][variant] > 0)
            {
                char text[80];
                std::snprintf(text, sizeof(text), " %s %u: %u,", NameOf(static_cast<WaterShader>(kind)), variant,
                              g_uses[kind][variant]);
                uses += text;
                g_uses[kind][variant] = 0;
            }
        }
    }
    VF_LOG_INFO("mop: water in %u of %u frames, shader hook renewed %u time(s), %u time(s) replaced;%s",
                g_framesWithWater, g_frames, g_renewals, g_replaced, uses.empty() ? " none" : uses.c_str());
    const WaterDepthTally depth = TakeWaterDepthTally();
    VF_LOG_INFO("mop:   the water's own depth kept in %u frame(s), given to the fog in %u, refused %u time(s)",
                depth.framesDrawn, depth.framesMerged, depth.refusals);
    ReportWaterLook();
    g_frames = 0;
    g_framesWithWater = 0;
    g_replaced = 0;
    g_renewals = 0;
}
}

void InstallWaterSurface(ID3D11DeviceContext* context)
{
    void* original = reinterpret_cast<void*>(g_realSetPixelShader);
    if (context &&
        RenewVtableSlot(context, kPSSetShaderSlot, reinterpret_cast<void*>(&SetPixelShaderWrapper), original))
    {
        g_realSetPixelShader = reinterpret_cast<SetPixelShaderFn>(original);
        ++g_renewals;
    }
}

void SwitchWaterView()
{
    g_view = g_view == WaterView::Own      ? WaterView::Client
             : g_view == WaterView::Client ? WaterView::Test
                                           : WaterView::Own;
    VF_LOG_INFO("mop: %s with Ctrl+F12", g_view == WaterView::Own      ? "our water"
                                         : g_view == WaterView::Client ? "the game's own water"
                                                                       : "water painted by its depth as a test");
}

void FinishWaterFrame(ID3D11DeviceContext* context)
{
    InstallWaterSurface(context);
    g_drawing = {};
    g_ownDrawn = false;
    FinishWaterDepthFrame();
    FinishWaterLookFrame();
    FinishSurveyFrame();
    ++g_frames;
    if (g_waterThisFrame)
    {
        ++g_framesWithWater;
        g_waterThisFrame = false;
    }
    if (g_frames >= kReportFrames)
    {
        Report();
    }
}
}
