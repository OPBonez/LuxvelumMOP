#include "world_fog_pass.h"

#include "depth_selection.h"
#include "effect_fog.h"
#include "fog_constants.h"
#include "frame_inputs.h"
#include "ground_level.h"
#include "half_fog.h"
#include "input_watch.h"
#include "light_shadow.h"
#include "noise_textures.h"
#include "pass_timer.h"
#include "pipeline_state.h"
#include "scene_texture.h"
#include "settings.h"
#include "sun_shafts.h"
#include "underwater_blur.h"
#include "world_grade.h"
#include "world_lamps.h"
#include "world_state.h"
#include "water_depth.h"
#include "water_surface.h"
#include "zone_fog.h"
#include "../log.h"

#include "shaders/mp_fullscreen_vs.h"
#include "shaders/mp_world_fog.h"
#include "shaders/mp_zone_fog_0.h"
#include "shaders/mp_zone_fog_1.h"
#include "shaders/mp_zone_fog_2.h"
#include "shaders/mp_zone_fog_3.h"
#include "shaders/mp_zone_fog_4.h"
#include "shaders/mp_zone_fog_5.h"
#include "shaders/mp_zone_fog_6.h"
#include "shaders/mp_zone_fog_7.h"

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
constexpr float kIndoorSettleSeconds = 0.35f;
constexpr float kEvenSteps = 16.0f;
constexpr float kBankSteps = 32.0f;
constexpr float kLeastGlowToHide = 0.015f;
constexpr UINT kFogResources = 10;
constexpr int kZoneShaders = 8;
constexpr UINT kShaftConstantSlot = 3;
constexpr UINT kHalfLightSlot = 8;
constexpr UINT kHalfReachSlot = 9;
static_assert(kFogResources <= kSavedShaderResourceSlots, "the client's resources in these slots are put back");

enum FogPart
{
    kShaftPart,
    kShadowPart,
    kMarchPart,
    kFinishPart
};

struct ShaderCode
{
    const BYTE* code;
    size_t size;
};

const ShaderCode kZoneShaderCode[kZoneShaders] = {
    {g_mp_zone_fog_0, sizeof(g_mp_zone_fog_0)},
    {g_mp_zone_fog_1, sizeof(g_mp_zone_fog_1)},
    {g_mp_zone_fog_2, sizeof(g_mp_zone_fog_2)},
    {g_mp_zone_fog_3, sizeof(g_mp_zone_fog_3)},
    {g_mp_zone_fog_4, sizeof(g_mp_zone_fog_4)},
    {g_mp_zone_fog_5, sizeof(g_mp_zone_fog_5)},
    {g_mp_zone_fog_6, sizeof(g_mp_zone_fog_6)},
    {g_mp_zone_fog_7, sizeof(g_mp_zone_fog_7)},
};

WorldFogSettings g_settings;
bool g_halfKeyHeld = false;
bool g_effectKeyHeld = false;
bool g_shown = true;
bool g_waterKeyHeld = false;
bool g_grassKeyHeld = false;
bool g_keyHeld = false;
bool g_zoneShown = true;
bool g_zoneKeyHeld = false;
bool g_stormShown = false;
bool g_stormKeyHeld = false;
bool g_lampKeyHeld = false;
bool g_lampsLit = false;
bool g_shaftsShown = true;
bool g_shaftKeyHeld = false;
bool g_shadowKeyHeld = false;
bool g_glowHidden = false;
bool g_gradeKeyHeld = false;
bool g_shaftsLit = false;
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
ID3D11PixelShader* g_simpleShader = nullptr;
ID3D11PixelShader* g_zoneShaders[kZoneShaders] = {};
ID3D11DepthStencilState* g_depthState = nullptr;
ID3D11RasterizerState* g_rasteriserState = nullptr;
ID3D11BlendState* g_blendState = nullptr;
ID3D11BlendState* g_replaceState = nullptr;
PassTimer g_timer;
ID3D11Buffer* g_constants = nullptr;
ID3D11Buffer* g_noiseConstants = nullptr;
ID3D11Buffer* g_lampConstants = nullptr;
LampTable g_lampTable;
bool g_lampTableTried = false;
NoiseTextures g_noise;
bool g_noiseReady = false;
bool g_noiseTried = false;
float g_deepestIndoors = 0.0f;
float g_indoors = 0.0f;
int g_notedLiquid = 0;
float g_deepestLiquid = 0.0f;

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
    g_timer.Release();
    ReleaseSceneTexture();
    SafeRelease(g_replaceState);
    ReleaseShafts();
    ReleaseLightShadow();
    ReleaseHalfFog();
    ReleaseLampTable(g_lampTable);
    ReleaseNoiseTextures(g_noise);
    g_noiseReady = false;
    SafeRelease(g_lampConstants);
    SafeRelease(g_noiseConstants);
    SafeRelease(g_constants);
    SafeRelease(g_blendState);
    SafeRelease(g_rasteriserState);
    SafeRelease(g_depthState);
    for (ID3D11PixelShader*& shader : g_zoneShaders)
    {
        SafeRelease(shader);
    }
    SafeRelease(g_simpleShader);
    SafeRelease(g_vertexShader);
}

bool CreateZoneShaders(ID3D11Device* device)
{
    for (int index = 0; index < kZoneShaders; ++index)
    {
        if (FAILED(device->CreatePixelShader(kZoneShaderCode[index].code, kZoneShaderCode[index].size, nullptr,
                                             &g_zoneShaders[index])))
        {
            return false;
        }
    }
    return true;
}

int ZoneShaderFor(bool lamps, bool shafts, bool half)
{
    return (lamps ? 1 : 0) + (shafts ? 2 : 0) + (half ? 4 : 0);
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
    D3D11_BLEND_DESC replace = {};
    replace.RenderTarget[0].RenderTargetWriteMask =
        D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
    D3D11_BUFFER_DESC constants = {};
    constants.ByteWidth = sizeof(FogConstants);
    constants.Usage = D3D11_USAGE_DYNAMIC;
    constants.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    constants.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    D3D11_BUFFER_DESC noise = constants;
    noise.ByteWidth = sizeof(NoiseConstants);
    D3D11_BUFFER_DESC lamps = constants;
    lamps.ByteWidth = sizeof(LampConstants);

    return SUCCEEDED(device->CreateVertexShader(g_mp_fullscreen_vs, sizeof(g_mp_fullscreen_vs), nullptr,
                                                &g_vertexShader)) &&
           SUCCEEDED(device->CreatePixelShader(g_mp_world_fog, sizeof(g_mp_world_fog), nullptr, &g_simpleShader)) &&
           CreateZoneShaders(device) &&
           SUCCEEDED(device->CreateBuffer(&lamps, nullptr, &g_lampConstants)) &&
           SUCCEEDED(device->CreateBlendState(&replace, &g_replaceState)) &&
           SUCCEEDED(device->CreateDepthStencilState(&depth, &g_depthState)) &&
           SUCCEEDED(device->CreateRasterizerState(&rasteriser, &g_rasteriserState)) &&
           SUCCEEDED(device->CreateBlendState(&blend, &g_blendState)) &&
           SUCCEEDED(device->CreateBuffer(&constants, nullptr, &g_constants)) &&
           SUCCEEDED(device->CreateBuffer(&noise, nullptr, &g_noiseConstants));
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
        g_noiseTried = false;
        g_lampTableTried = false;
        g_failed = false;
    }
    if (!g_failed && !g_vertexShader && !CreateResources(device))
    {
        g_failed = true;
        ReleaseResources();
        VF_LOG_ERROR("mop: the fog could not create its Direct3D resources");
    }
    else if (!g_failed && !g_noiseReady && !g_noiseTried)
    {
        g_noiseTried = true;
        g_noiseReady = CreateNoiseTextures(device, g_noise);
        VF_LOG_INFO("mop: the drifting fog's textures %s", g_noiseReady ? "are ready" : "could NOT be made");
    }
    device->Release();
    return !g_failed;
}

double SecondsNow()
{
    LARGE_INTEGER ticks = {};
    LARGE_INTEGER perSecond = {};
    QueryPerformanceCounter(&ticks);
    QueryPerformanceFrequency(&perSecond);
    return static_cast<double>(ticks.QuadPart) / static_cast<double>(perSecond.QuadPart);
}

bool LampTableReady(const LampScattering& scattering)
{
    if (!g_lampTableTried || g_lampTable.phase != LampPhase(scattering))
    {
        g_lampTableTried = true;
        const double started = SecondsNow();
        const bool made = CreateLampTable(g_resourceDevice, LampPhase(scattering), g_lampTable);
        VF_LOG_INFO("mop: the lamps' table %s for phase %.2f in %.1f ms, most light %.3f, moment from %.1f over %.1f",
                    made ? "is ready" : "could NOT be made", g_lampTable.phase, (SecondsNow() - started) * 1000.0,
                    g_lampTable.mostLight, g_lampTable.leastMoment, g_lampTable.momentRange);
    }
    return g_lampTable.view != nullptr;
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

bool Upload(ID3D11DeviceContext* context, ID3D11Buffer* buffer, const void* data, size_t size)
{
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    if (FAILED(context->Map(buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
    {
        return false;
    }
    std::memcpy(mapped.pData, data, size);
    context->Unmap(buffer, 0);
    return true;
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

FogConstants ConstantsFor(const FrameInputs& inputs, unsigned width, unsigned height, float seconds)
{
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

bool AnyBanks(const ZoneFog& zone)
{
    return std::any_of(zone.banks, zone.banks + zone.layerCount,
                       [](const LayerBanks& banks) { return banks.presence > 0.0f; });
}

bool GlowsAroundTheLight(const ZoneFog& zone)
{
    return std::any_of(zone.layers, zone.layers + zone.layerCount, [](const ZoneLayer& layer) {
        return std::max({layer.diffuse[0], layer.diffuse[1], layer.diffuse[2]}) > kLeastGlowToHide;
    });
}

void WatchInputs(const FogConstants& constants, bool authored, float indoors)
{
    WatchValue("zone fog used", authored ? 1.0f : 0.0f, 0.5f);
    WatchValue("layers", constants.march[0], 0.5f);
    WatchValue("far distance", constants.ground[1], 1.0f);
    WatchValue("depth range", constants.screen[3], 1.0e-4f);
    WatchValue("light x", constants.light[0], 2.0e-3f);
    WatchValue("light y", constants.light[1], 2.0e-3f);
    WatchValue("light z", constants.light[2], 2.0e-3f);
    WatchValue("camera x", constants.camera[0], 0.05f);
    WatchValue("camera y", constants.camera[1], 0.05f);
    WatchValue("camera z", constants.camera[2], 0.05f);
    WatchValue("forward x", constants.forward[0], 5.0e-3f);
    WatchValue("forward y", constants.forward[1], 5.0e-3f);
    WatchValue("forward z", constants.forward[2], 5.0e-3f);
    const ZoneLayer& last = constants.zoneLayers[std::max(static_cast<int>(constants.march[0]) - 1, 0)];
    WatchValue("thickness", last.density * 1000.0f, 0.02f);
    WatchValue("own colour", last.emissive[1], 0.01f);
    WatchValue("sunlit colour", last.diffuse[0], 0.05f);
    WatchValue("indoors", indoors, 0.05f);
    WatchValue("glow allowance", constants.march[2], 0.02f);
    WatchValue("fog top", last.upperHeight - constants.camera[2], 0.1f);
    FinishWatchedFrame();
}

float SettleIndoors(float wanted, float seconds)
{
    g_indoors += (wanted - g_indoors) * (1.0f - std::exp(-seconds / kIndoorSettleSeconds));
    return g_indoors;
}

void NoteIndoors(float indoors)
{
    if (indoors > 0.0f)
    {
        if (g_deepestIndoors <= 0.0f)
        {
            VF_LOG_INFO("mop: the camera went indoors");
        }
        g_deepestIndoors = std::max(g_deepestIndoors, indoors);
    }
    else if (g_deepestIndoors > 0.0f)
    {
        VF_LOG_INFO("mop: the camera came outdoors, at its deepest %.2f with %.2f of the fog kept", g_deepestIndoors,
                    IndoorDensityScale(g_deepestIndoors));
        g_deepestIndoors = 0.0f;
    }
}

void ReportCost()
{
    const PassCost cost = g_timer.TakeCost();
    VF_LOG_INFO("mop: the fog takes %.2f ms of the graphics card per frame, over %u measured: shafts %.2f, "
                "shadow %.2f, march at half size %.2f, finish %.2f", cost.milliseconds, cost.frames, cost.parts[kShaftPart],
                cost.parts[kShadowPart], cost.parts[kMarchPart], cost.parts[kFinishPart]);
}

void NoteLamps(bool lit)
{
    if (lit != g_lampsLit)
    {
        ReportCost();
        VF_LOG_INFO("mop: %s", lit ? "lamps now glow in the fog" : "no lamp glows in the fog any more");
        g_lampsLit = lit;
    }
}

void NoteShafts(bool lit)
{
    if (lit != g_shaftsLit)
    {
        ReportCost();
        VF_LOG_INFO("mop: %s", lit ? "sun shafts are now drawn" : "no sun shafts are drawn any more");
        g_shaftsLit = lit;
    }
}

void NoteHiddenGlow(bool hidden)
{
    if (hidden != g_glowHidden)
    {
        ReportCost();
        VF_LOG_INFO("mop: %s", hidden ? "things in front of the light are now looked for"
                                      : "things in front of the light are not looked for any more");
        g_glowHidden = hidden;
    }
}

void NoteLiquid(const SkyState& sky)
{
    const int type = sky.liquid == CameraLiquid::None ? 0 : sky.liquidType;
    if (type != g_notedLiquid)
    {
        ReportCost();
        if (g_notedLiquid != 0)
        {
            VF_LOG_INFO("mop: the camera left liquid %d, at its deepest %.1f yd under the surface", g_notedLiquid,
                        g_deepestLiquid);
            NoteUnderwaterBlurEnded();
        }
        if (type != 0)
        {
            VF_LOG_INFO("mop: the camera went into liquid %d, %s", type,
                        sky.liquid == CameraLiquid::Water ? "water" : "lava or slime, no fog is drawn in it");
        }
        g_notedLiquid = type;
        g_deepestLiquid = 0.0f;
    }
    g_deepestLiquid = std::max(g_deepestLiquid, sky.surfaceAbove);
}

bool PressedWithControl(HWND window, int key, bool& heldBefore)
{
    const bool held = GetForegroundWindow() == window && (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0 &&
                      (GetAsyncKeyState(key) & 0x8000) != 0;
    const bool pressed = held && !heldBefore;
    heldBefore = held;
    return pressed;
}

void PollToggle(HWND window)
{
    if (PressedWithControl(window, VK_F2, g_effectKeyHeld))
    {
        FlipSetting("TransparentFog");
    }
    if (PressedWithControl(window, VK_F3, g_halfKeyHeld))
    {
        FlipSetting("FogHalfSize");
    }
    if (PressedWithControl(window, VK_F4, g_grassKeyHeld))
    {
        FlipSetting("GrassWind");
    }
    if (PressedWithControl(window, VK_F5, g_shadowKeyHeld))
    {
        FlipSetting("LightShadow");
    }
    if (PressedWithControl(window, VK_F6, g_gradeKeyHeld))
    {
        SwitchWorldGrade();
    }
    if (PressedWithControl(window, VK_F7, g_shaftKeyHeld))
    {
        FlipFogSwitch(FogSwitch::Shafts);
    }
    if (PressedWithControl(window, VK_F8, g_lampKeyHeld))
    {
        FlipSetting("LocalLights");
    }
    if (PressedWithControl(window, VK_F9, g_stormKeyHeld))
    {
        FlipFogSwitch(FogSwitch::StormTest);
    }
    if (PressedWithControl(window, VK_F10, g_zoneKeyHeld))
    {
        FlipFogSwitch(FogSwitch::ZoneFog);
    }
    if (PressedWithControl(window, VK_F11, g_keyHeld))
    {
        FlipFogSwitch(FogSwitch::Fog);
    }
    if (PressedWithControl(window, VK_F12, g_waterKeyHeld))
    {
        SwitchWaterView();
    }
}

bool& ShownOf(FogSwitch part)
{
    switch (part)
    {
    case FogSwitch::ZoneFog:
        return g_zoneShown;
    case FogSwitch::StormTest:
        return g_stormShown;
    case FogSwitch::Shafts:
        return g_shaftsShown;
    case FogSwitch::Fog:
        break;
    }
    return g_shown;
}

const char* NameOf(FogSwitch part)
{
    switch (part)
    {
    case FogSwitch::ZoneFog:
        return "the zones' own fog";
    case FogSwitch::StormTest:
        return "the storm's fog as a test";
    case FogSwitch::Shafts:
        return "light shafts";
    case FogSwitch::Fog:
        break;
    }
    return "fog";
}
}

void ConfigureWorldFog(const WorldFogSettings& settings)
{
    g_settings = settings;
}

void UpdateWorldFog(const WorldFogSettings& settings)
{
    if (settings.halfSize != g_settings.halfSize || settings.lightShadow != g_settings.lightShadow)
    {
        ReportCost();
    }
    const bool enabled = g_settings.enabled;
    g_settings = settings;
    g_settings.enabled = enabled;
}

bool FogSwitchOn(FogSwitch part)
{
    return ShownOf(part);
}

void FlipFogSwitch(FogSwitch part)
{
    ReportCost();
    bool& shown = ShownOf(part);
    shown = !shown;
    VF_LOG_INFO("mop: %s switched %s", NameOf(part), shown ? "on" : "off");
}

bool WorldFogEnabled()
{
    return g_settings.enabled;
}

bool ZoneFogShown()
{
    return g_settings.enabled && g_shown && g_zoneShown;
}

bool EffectsKeepTheirOwnFog()
{
    return ZoneFogShown() && g_settings.effectsApart;
}

bool StormShownAsTest()
{
    return g_stormShown;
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

    FrameInputs frame = *inputs;
    SkyState sky;
    const bool skyKnown = ReadSkyState(sky);
    if (skyKnown)
    {
        std::memcpy(frame.lightDirection, sky.toBody, sizeof(frame.lightDirection));
    }
    if (g_stormShown)
    {
        sky.storm = 1.0f;
    }
    if (!UnderwaterFogOn())
    {
        sky.liquid = CameraLiquid::None;
        sky.surfaceAbove = 0.0f;
    }
    NoteLiquid(sky);
    if (sky.liquid == CameraLiquid::Opaque)
    {
        return;
    }
    sky.indoors = InteriorAware() ? sky.indoors : 0.0f;
    NoteIndoors(sky.indoors);
    const float seconds = SecondsSinceLastDraw();
    sky.indoors = SettleIndoors(sky.indoors, seconds);
    FogConstants constants = ConstantsFor(frame, width, height, seconds);
    if (sky.liquid == CameraLiquid::Water)
    {
        BendIntoWater(sky.storm, constants.light);
    }
    constants.light[3] *= 1.0f - sky.indoors;
    constants.layers[0] *= IndoorDensityScale(sky.indoors);
    constants.layers[2] *= IndoorDensityScale(sky.indoors);
    ZoneFogMoment moment;
    moment.sky = skyKnown ? &sky : nullptr;
    moment.clientFogColour = g_colour;
    moment.farClip = constants.ground[1];
    moment.seconds = SecondsNow();
    moment.glowFollows = GlowStepFollows() || GlowStepIsUsual();
    moment.noiseReady = g_noiseReady;
    ZoneFog zone = {};
    ID3D11ShaderResourceView* const sceneCopy =
        g_zoneShown && ResolveZoneFog(frame, moment, zone) ? CopyScene(context, scene) : nullptr;
    const bool authored = sceneCopy != nullptr;
    if (sky.liquid == CameraLiquid::Water && !authored)
    {
        return;
    }
    constants.ground[2] = sky.surfaceAbove;
    constants.march[0] = static_cast<float>(zone.layerCount);
    constants.march[1] = zone.maxDistance;
    constants.march[2] = zone.glow;
    constants.march[3] = AnyBanks(zone) ? kBankSteps : kEvenSteps;
    std::memcpy(constants.zoneLayers, zone.layers, sizeof(constants.zoneLayers));
    WatchInputs(constants, authored, sky.indoors);
    if (authored && EffectsKeepTheirOwnFog())
    {
        KeepFogForEffects(constants, zone);
    }
    NoiseConstants noise = {};
    std::memcpy(noise.patches, zone.patches, sizeof(noise.patches));
    std::memcpy(noise.layers, zone.banks, sizeof(noise.layers));
    LampConstants lamps = {};
    const bool lampsLit =
        authored && zone.lamps.intensity > 0.0f && LampTableReady(zone.lamps) &&
        GatherLamps(frame, sky.inRoom, moment.seconds, zone.lamps, g_lampTable, lamps) > 0;
    NoteLamps(lampsLit);
    ShaftConstants shafts = {};
    const bool shaftsLit = authored && g_shaftsShown && AimShafts(frame, zone.shafts, width, height, shafts) &&
                           ShaftsReady(g_resourceDevice, width, height);
    NoteShafts(shaftsLit);
    if (!Upload(context, g_constants, &constants, sizeof(constants)) ||
        !Upload(context, g_noiseConstants, &noise, sizeof(noise)) ||
        !Upload(context, g_lampConstants, &lamps, sizeof(lamps)))
    {
        return;
    }

    PipelineState state;
    SavePipelineState(context, state);
    D3D11_VIEWPORT viewport = {};
    viewport.Width = static_cast<FLOAT>(width);
    viewport.Height = static_cast<FLOAT>(height);
    viewport.MaxDepth = 1.0f;
    ID3D11ShaderResourceView* const noResources[kFogResources] = {};
    ID3D11Buffer* buffers[kSavedPixelConstantSlots] = {g_constants, g_noiseConstants, g_lampConstants,
                                                      shaftsLit ? ShaftConstantBuffer() : nullptr};

    context->RSSetState(g_rasteriserState);
    context->IASetInputLayout(nullptr);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->IASetIndexBuffer(nullptr, DXGI_FORMAT_UNKNOWN, 0);
    context->VSSetShader(g_vertexShader, nullptr, 0);
    context->GSSetShader(nullptr, nullptr, 0);
    context->HSSetShader(nullptr, nullptr, 0);
    context->DSSetShader(nullptr, nullptr, 0);
    context->PSSetConstantBuffers(0, kSavedPixelConstantSlots, buffers);
    g_timer.Begin(context);
    ID3D11ShaderResourceView* const depthView = SceneDepthWithWater(context, depth->view);
    context->OMSetDepthStencilState(g_depthState, 0);
    const bool shaftsDrawn = shaftsLit && DrawShafts(context, {depthView, sceneCopy}, shafts);
    if (shaftsLit && !shaftsDrawn)
    {
        buffers[kShaftConstantSlot] = nullptr;
        context->PSSetConstantBuffers(0, kSavedPixelConstantSlots, buffers);
    }
    g_timer.Mark(context, kShaftPart);
    const bool hidesLight = authored && skyKnown && g_settings.lightShadow &&
                            sky.liquid == CameraLiquid::None && GlowsAroundTheLight(zone) &&
                            LightShadowReady(g_resourceDevice, width, height);
    NoteHiddenGlow(hidesLight);
    const LightShadow lightShadow = hidesLight ? DrawLightShadow(context, depthView) : LightShadow{};
    g_timer.Mark(context, kShadowPart);
    ID3D11ShaderResourceView* resources[kFogResources] = {
        depthView,     sceneCopy,        g_noise.patches,
        g_noise.banks, g_lampTable.view, shaftsDrawn ? ShaftPicture() : nullptr,
        lightShadow.nearer, lightShadow.farther};
    context->PSSetSamplers(0, 1, &g_noise.wrap);
    const bool half = authored && g_settings.halfSize && HalfFogReady(g_resourceDevice, width, height);
    if (half)
    {
        const HalfFogPicture picture = DrawHalfFog(context, lampsLit, resources, kFogResources);
        resources[kHalfLightSlot] = picture.light;
        resources[kHalfReachSlot] = picture.reach;
        g_timer.Mark(context, kMarchPart);
    }
    context->OMSetRenderTargets(1, &scene, nullptr);
    context->RSSetViewports(1, &viewport);
    context->OMSetBlendState(authored ? g_replaceState : g_blendState, nullptr, 0xFFFFFFFF);
    ID3D11PixelShader* const zoneShader = g_zoneShaders[ZoneShaderFor(lampsLit, shaftsDrawn, half)];
    context->PSSetShader(authored ? zoneShader : g_simpleShader, nullptr, 0);
    context->PSSetShaderResources(0, kFogResources, resources);
    context->Draw(3, 0);
    g_timer.Mark(context, kFinishPart);
    g_timer.End(context);
    context->PSSetShaderResources(0, kFogResources, noResources);
    RestorePipelineState(context, state);
    if (sky.liquid == CameraLiquid::Water && !UnderwaterBlurKept())
    {
        LeaveOutUnderwaterBlur();
    }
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
        ReportCost();
        ReportWatch();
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
