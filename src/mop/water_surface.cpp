#include "water_surface.h"

#include "client_shaders.h"
#include "depth_selection.h"
#include "effect_fog.h"
#include "interface_start.h"
#include "ripple_step.h"
#include "vtable_hook.h"
#include "water_depth.h"
#include "water_look.h"
#include "water_survey.h"
#include "world_fog_pass.h"
#include "../log.h"

#include "shaders/mp_water_surface_coarse.h"
#include "shaders/mp_water_surface_full.h"
#include "shaders/mp_water_surface_mirror.h"
#include "shaders/mp_water_test_above.h"
#include "shaders/mp_water_test_below.h"
#include "shaders/mp_water_test_fog.h"
#include "shaders/mp_water_underside.h"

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
constexpr unsigned kOwnShaderCount = 3;
constexpr unsigned kVariantsPerShader = 2;
constexpr unsigned kOwnVariants = kOwnShaderCount * kVariantsPerShader;
constexpr unsigned kBelowVariantsPerKind = 9;
constexpr unsigned kFirstRippledBelow = 6;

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

constexpr OwnShaderCode kOwnShaders[kOwnShaderCount] = {
    {g_mp_water_surface_full, sizeof(g_mp_water_surface_full)},
    {g_mp_water_surface_coarse, sizeof(g_mp_water_surface_coarse)},
    {g_mp_water_surface_mirror, sizeof(g_mp_water_surface_mirror)},
};

SetPixelShaderFn g_realSetPixelShader = nullptr;
SetTopologyFn g_realSetTopology = nullptr;
WaterShaderChoice g_drawing;
RippleShader g_spreading = RippleShader::None;
ID3D11PixelShader* g_rippleShader = nullptr;
ID3D11PixelShader* g_rippleBound = nullptr;
ID3D11Device* g_device = nullptr;
ID3D11PixelShader* g_testShaders[kWaterShaderKinds] = {};
ID3D11PixelShader* g_ownShaders[kOwnShaderCount] = {};
ID3D11PixelShader* g_undersideShader = nullptr;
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
    if (g_undersideShader)
    {
        g_undersideShader->Release();
        g_undersideShader = nullptr;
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
    for (unsigned index = 0; index < kOwnShaderCount; ++index)
    {
        const HRESULT hr = device->CreatePixelShader(kOwnShaders[index].bytes, kOwnShaders[index].size, nullptr,
                                                     &g_ownShaders[index]);
        if (FAILED(hr))
        {
            VF_LOG_ERROR("mop: our water shader %u could not be made, hr 0x%08X", index,
                         static_cast<unsigned>(hr));
            g_failed = true;
        }
    }
    if (FAILED(device->CreatePixelShader(g_mp_water_underside, sizeof(g_mp_water_underside), nullptr,
                                         &g_undersideShader)))
    {
        VF_LOG_ERROR("mop: the shader for the water's surface from below could not be made, the game's own stays");
        g_undersideShader = nullptr;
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
    if (choice.kind == WaterShader::FromBelow)
    {
        g_ownDrawn = g_undersideShader && choice.variant % kBelowVariantsPerKind >= kFirstRippledBelow &&
                     WorldFogEnabled() && WaterLookReady(context) && WaterGlowKnown();
        return g_ownDrawn ? g_undersideShader : nullptr;
    }
    const bool ours = choice.kind == WaterShader::FromAbove && choice.variant >= kFirstOwnVariant &&
                      choice.variant < kFirstOwnVariant + kOwnVariants && WorldFogEnabled() && WaterLookReady(context);
    g_ownDrawn = ours;
    return ours ? g_ownShaders[(choice.variant - kFirstOwnVariant) / kVariantsPerShader] : nullptr;
}

void ChooseRippleShader(ID3D11DeviceContext* context)
{
    ID3D11PixelShader* const ours = RippleShaderFor(context, g_spreading, g_view != WaterView::Client);
    ID3D11PixelShader* const wanted = ours ? ours : g_rippleShader;
    if (wanted != g_rippleBound)
    {
        g_realSetPixelShader(context, wanted, nullptr, 0);
        g_rippleBound = wanted;
    }
}

void STDMETHODCALLTYPE SetTopologyWrapper(ID3D11DeviceContext* context, D3D11_PRIMITIVE_TOPOLOGY topology)
{
    const SetTopologyFn real = g_realSetTopology;
    BeforeEffectDraw(context);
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
    if (g_spreading != RippleShader::None && !DepthSelectionSuspended())
    {
        EndRippleDraw(context);
        ChooseRippleShader(context);
    }
    real(context, topology);
}

void WatchWaterDraws(ID3D11DeviceContext* context)
{
    if (AwaitingInterface() || (*reinterpret_cast<void***>(context))[kSetTopologySlot] ==
                                   reinterpret_cast<void*>(&SetTopologyWrapper))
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
    if (EffectsKeepTheirOwnFog())
    {
        WatchWaterDraws(context);
    }
    if (g_spreading != RippleShader::None)
    {
        EndRippleDraw(context);
    }
    const WaterShaderChoice choice = WaterShaderInUse(shader);
    g_drawing = choice;
    g_ownDrawn = false;
    g_spreading = choice.kind == WaterShader::None ? RippleShaderInUse(shader) : RippleShader::None;
    if (g_spreading != RippleShader::None)
    {
        g_rippleShader = shader;
        g_rippleBound = shader;
        WatchWaterDraws(context);
    }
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
    ReportRippleStep();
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
    ShowWaterView(g_view == WaterView::Own      ? WaterView::Client
                  : g_view == WaterView::Client ? WaterView::Test
                                                : WaterView::Own);
}

void ShowWaterView(WaterView view)
{
    g_view = view;
    VF_LOG_INFO("mop: %s", view == WaterView::Own      ? "our water and ripples"
                           : view == WaterView::Client ? "the game's own water and ripples"
                                                       : "water painted by its depth as a test");
}

WaterView ShownWaterView()
{
    return g_view;
}

void FinishWaterFrame(ID3D11DeviceContext* context)
{
    InstallWaterSurface(context);
    g_drawing = {};
    g_ownDrawn = false;
    g_spreading = RippleShader::None;
    FinishEffectFrame(context);
    FinishRippleFrame();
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
