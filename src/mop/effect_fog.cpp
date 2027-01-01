#include "effect_fog.h"

#include "client_effects.h"
#include "client_image_18414.h"
#include "depth_selection.h"
#include "effect_line.h"
#include "interface_start.h"
#include "water_depth.h"
#include "world_fog_pass.h"
#include "world_state.h"
#include "../log.h"

#include <intrin.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <map>
#include <set>
#include <string>

namespace mop
{
namespace
{
constexpr ULONG kMostCallers = 32;
constexpr unsigned kMostSearches = 2000;
constexpr unsigned kReportFrames = 1800;
constexpr unsigned kMostSightings = 90;
constexpr unsigned kMostTraces = 3;
constexpr unsigned kTraceAfterFrames = 300;
constexpr unsigned kLensRow = 0;
constexpr unsigned kCurveRow = 26;
constexpr unsigned kPlaceRow = 27;
constexpr unsigned kFogColourRow = 2;
constexpr float kSameLens = 2.0e-3f;
constexpr float kSamePlace = 0.05f;
constexpr float kAtTheCamera = 0.01f;

enum class Search
{
    Looking,
    Fogged,
    GivenUp
};

enum class Mixing
{
    Solid,
    Alpha,
    Additive,
    Darkening,
    Doubling,
    Other
};

struct Moment
{
    uintptr_t rva;
    const char* name;
    unsigned frames;
};

struct StageBuffer
{
    ID3D11Buffer* ours = nullptr;
    ID3D11Buffer* clients = nullptr;
};

struct Tally
{
    unsigned frames = 0;
    unsigned wanted = 0;
    unsigned found = 0;
    unsigned inWater = 0;
    unsigned refused = 0;
    unsigned searches = 0;
    unsigned skipped = 0;
    unsigned fogged = 0;
    unsigned placed = 0;
    unsigned left = 0;
    unsigned otherLens = 0;
    double seconds = 0.0;
};

Moment g_moments[] = {
    {kModelsAfterWaterRva, "the models after the water", 0},
    {kLastModelsRva, "the last models", 0},
    {kAfterLastModelsRva, "what follows the last models", 0},
    {kAfterTheWorldRva, "what follows the world", 0},
};

Search g_search = Search::Looking;
unsigned g_searches = 0;
const uintptr_t* g_worldCall = nullptr;
bool g_reportedFirst = false;
bool g_fogKept = false;
bool g_fogUsual = false;
float g_lens[2] = {};
float g_viewShift[3] = {};
ID3D11Device* g_device = nullptr;
bool g_failed = false;
StageBuffer g_vertex;
StageBuffer g_pixel;
Tally g_tally;
std::set<std::string> g_sightings;
std::map<uintptr_t, unsigned> g_askedFrom;
unsigned g_traces = 0;
unsigned g_framesMissed = 0;
double g_secondsPerTick = 0.0;
alignas(16) float g_vertexRows[kClientConstantRows][4];
alignas(16) float g_pixelRows[kClientConstantRows][4];

template <typename T>
void SafeRelease(T*& object)
{
    if (object)
    {
        object->Release();
        object = nullptr;
    }
}

LONGLONG Ticks()
{
    LARGE_INTEGER ticks = {};
    QueryPerformanceCounter(&ticks);
    return ticks.QuadPart;
}

double SecondsSince(LONGLONG ticks)
{
    if (g_secondsPerTick == 0.0)
    {
        LARGE_INTEGER perSecond = {};
        QueryPerformanceFrequency(&perSecond);
        g_secondsPerTick = 1.0 / static_cast<double>(perSecond.QuadPart);
    }
    return static_cast<double>(Ticks() - ticks) * g_secondsPerTick;
}

bool EnsureBuffers(ID3D11DeviceContext* context)
{
    ID3D11Device* device = nullptr;
    context->GetDevice(&device);
    device->Release();
    if (device == g_device)
    {
        return !g_failed;
    }
    SafeRelease(g_vertex.ours);
    SafeRelease(g_pixel.ours);
    g_device = device;
    D3D11_BUFFER_DESC shape = {};
    shape.ByteWidth = kClientConstantBytes;
    shape.Usage = D3D11_USAGE_DEFAULT;
    shape.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    g_failed = FAILED(device->CreateBuffer(&shape, nullptr, &g_vertex.ours)) ||
               FAILED(device->CreateBuffer(&shape, nullptr, &g_pixel.ours));
    if (g_failed)
    {
        VF_LOG_ERROR("mop: the buffers for the effects' own fog could not be made, they keep the scene's fog");
    }
    return !g_failed;
}

Mixing MixingOf(ID3D11DeviceContext* context)
{
    ID3D11BlendState* state = nullptr;
    FLOAT factor[4];
    UINT mask = 0;
    context->OMGetBlendState(&state, factor, &mask);
    if (!state)
    {
        return Mixing::Solid;
    }
    D3D11_BLEND_DESC shape = {};
    state->GetDesc(&shape);
    state->Release();
    const D3D11_RENDER_TARGET_BLEND_DESC& target = shape.RenderTarget[0];
    if (!target.BlendEnable)
    {
        return Mixing::Solid;
    }
    if (target.DestBlend == D3D11_BLEND_ONE ||
        (target.SrcBlend == D3D11_BLEND_ONE && target.DestBlend == D3D11_BLEND_INV_SRC_ALPHA))
    {
        return Mixing::Additive;
    }
    if (target.SrcBlend == D3D11_BLEND_SRC_ALPHA && target.DestBlend == D3D11_BLEND_INV_SRC_ALPHA)
    {
        return Mixing::Alpha;
    }
    if (target.SrcBlend == D3D11_BLEND_DEST_COLOR && target.DestBlend == D3D11_BLEND_SRC_COLOR)
    {
        return Mixing::Doubling;
    }
    if ((target.SrcBlend == D3D11_BLEND_DEST_COLOR && target.DestBlend == D3D11_BLEND_ZERO) ||
        (target.SrcBlend == D3D11_BLEND_ZERO && target.DestBlend == D3D11_BLEND_SRC_COLOR))
    {
        return Mixing::Darkening;
    }
    return target.SrcBlend == D3D11_BLEND_ONE && target.DestBlend == D3D11_BLEND_ZERO ? Mixing::Solid : Mixing::Other;
}

const char* NameOf(Mixing mixing)
{
    switch (mixing)
    {
    case Mixing::Solid:
        return "solid";
    case Mixing::Alpha:
        return "see-through";
    case Mixing::Additive:
        return "adds light";
    case Mixing::Darkening:
        return "darkens";
    case Mixing::Doubling:
        return "doubles";
    default:
        return "mixes otherwise";
    }
}

void ColourFor(Mixing mixing, const float* fog, float* colour)
{
    for (int channel = 0; channel < 3; ++channel)
    {
        colour[channel] = mixing == Mixing::Additive    ? 0.0f
                          : mixing == Mixing::Darkening ? 1.0f
                          : mixing == Mixing::Doubling  ? 0.5f
                                                        : fog[channel];
    }
}

bool CannotBeTheMoment()
{
    const auto* const here = static_cast<const uintptr_t*>(_AddressOfReturnAddress());
    const auto* const end = static_cast<const uintptr_t*>(reinterpret_cast<const NT_TIB*>(NtCurrentTeb())->StackBase);
    const uintptr_t* const innerCall = g_worldCall - kSeeThroughWorldCalls / sizeof(uintptr_t);
    if (!g_worldCall || innerCall <= here || g_worldCall >= end)
    {
        return false;
    }
    if (*g_worldCall != g_clientImage.Resolve(kAfterSeeThroughWorldRva))
    {
        return *g_worldCall == g_clientImage.Resolve(kSolidWorldRva);
    }
    for (const Moment& moment : g_moments)
    {
        if (*innerCall == g_clientImage.Resolve(moment.rva))
        {
            return false;
        }
    }
    return true;
}

void RememberTheWorldCall()
{
    const auto* const here = static_cast<const uintptr_t*>(_AddressOfReturnAddress());
    const auto* const end = static_cast<const uintptr_t*>(reinterpret_cast<const NT_TIB*>(NtCurrentTeb())->StackBase);
    const uintptr_t wanted = g_clientImage.Resolve(kSolidWorldRva);
    for (const uintptr_t* place = end - 1; place > here; --place)
    {
        if (*place == wanted)
        {
            g_worldCall = place;
            return;
        }
    }
}

void TraceCallers(void* const* callers, USHORT count)
{
    std::string line;
    for (USHORT index = 0; index < count; ++index)
    {
        const uintptr_t address = reinterpret_cast<uintptr_t>(callers[index]);
        char entry[32];
        std::snprintf(entry, sizeof(entry), g_clientImage.Contains(address) ? " %llX" : " outside",
                      static_cast<unsigned long long>(address - g_clientImage.base()));
        line += entry;
    }
    VF_LOG_INFO("mop: a see-through draw is asked for by%s", line.c_str());
}

Moment* MomentOfThisDraw()
{
    void* callers[kMostCallers] = {};
    const USHORT count = RtlCaptureStackBackTrace(1, kMostCallers, callers, nullptr);
    ++g_searches;
    if (g_framesMissed >= kTraceAfterFrames && g_traces < kMostTraces && g_searches % 7 == 1)
    {
        ++g_traces;
        TraceCallers(callers, count);
    }
    for (USHORT index = 0; index < count; ++index)
    {
        if (reinterpret_cast<uintptr_t>(callers[index]) == g_clientImage.Resolve(kSolidWorldRva))
        {
            RememberTheWorldCall();
            return nullptr;
        }
        const uintptr_t rva = reinterpret_cast<uintptr_t>(callers[index]) - g_clientImage.base();
        if (rva > kSeeThroughWorldRva && rva < kSeeThroughWorldEndRva)
        {
            ++g_askedFrom[rva];
        }
        for (Moment& moment : g_moments)
        {
            if (reinterpret_cast<uintptr_t>(callers[index]) == g_clientImage.Resolve(moment.rva))
            {
                return &moment;
            }
        }
    }
    return nullptr;
}

bool CameraInLiquid()
{
    SkyState sky;
    return !ReadSkyState(sky) || sky.liquid != CameraLiquid::None;
}

void LookForTheMoment(ID3D11DeviceContext* context)
{
    if (!g_fogUsual || !g_clientImage.attached() || !GlowStepIsUsual())
    {
        return;
    }
    if (CannotBeTheMoment())
    {
        ++g_tally.skipped;
        return;
    }
    if (MixingOf(context) == Mixing::Solid)
    {
        return;
    }
    Moment* const moment = MomentOfThisDraw();
    if (!moment)
    {
        if (g_searches >= kMostSearches)
        {
            g_search = Search::GivenUp;
        }
        return;
    }
    g_search = Search::GivenUp;
    if (CameraInLiquid())
    {
        ++g_tally.inWater;
        return;
    }
    EndWaterDraws(context);
    g_fogKept = false;
    if (EnsureBuffers(context) && FinishSceneEarly(context) && g_fogKept)
    {
        g_search = Search::Fogged;
        ++moment->frames;
        ++g_tally.found;
        if (!g_reportedFirst)
        {
            g_reportedFirst = true;
            VF_LOG_INFO("mop: the fog is drawn before the effects, first at %s after %u searches", moment->name,
                        g_searches);
        }
    }
    else
    {
        ++g_tally.refused;
    }
}

bool SeenThroughTheSameLens()
{
    const float* const across = g_vertexRows[kLensRow];
    const float* const up = g_vertexRows[kLensRow + 1];
    const float* const away = g_vertexRows[kLensRow + 3];
    return std::fabs(across[0] - g_lens[0]) < kSameLens && std::fabs(up[1] - g_lens[1]) < kSameLens &&
           std::fabs(away[2] - 1.0f) < kSameLens;
}

bool PlaceOfTheModel(const DrawnEffect& effect, float* place)
{
    if (effect.place == ModelPlace::PerModel)
    {
        return false;
    }
    float shift = 0.0f;
    float size = 0.0f;
    for (int axis = 0; axis < 3; ++axis)
    {
        place[axis] = g_vertexRows[kPlaceRow + axis][3];
        shift = std::fmax(shift, std::fabs(place[axis] - g_viewShift[axis]));
        size = std::fmax(size, std::fabs(place[axis]));
    }
    return shift > kSamePlace && size > kAtTheCamera;
}

void Bind(ID3D11DeviceContext* context, StageBuffer& stage, bool vertex, const void* rows)
{
    context->UpdateSubresource(stage.ours, 0, nullptr, rows, 0, 0);
    ID3D11Buffer* bound = nullptr;
    vertex ? context->VSGetConstantBuffers(0, 1, &bound) : context->PSGetConstantBuffers(0, 1, &bound);
    if (bound == stage.ours)
    {
        bound->Release();
        return;
    }
    SafeRelease(stage.clients);
    stage.clients = bound;
    vertex ? context->VSSetConstantBuffers(0, 1, &stage.ours) : context->PSSetConstantBuffers(0, 1, &stage.ours);
}

void Unbind(ID3D11DeviceContext* context, StageBuffer& stage, bool vertex)
{
    if (!stage.clients)
    {
        return;
    }
    ID3D11Buffer* bound = nullptr;
    vertex ? context->VSGetConstantBuffers(0, 1, &bound) : context->PSGetConstantBuffers(0, 1, &bound);
    if (bound == stage.ours)
    {
        vertex ? context->VSSetConstantBuffers(0, 1, &stage.clients)
               : context->PSSetConstantBuffers(0, 1, &stage.clients);
    }
    SafeRelease(bound);
    SafeRelease(stage.clients);
}

void NoteSighting(const DrawnEffect& effect, Mixing mixing, bool sameLens, const float* place, bool placed,
                  const EffectFogLine* line)
{
    if (g_sightings.size() >= kMostSightings)
    {
        return;
    }
    char key[200];
    std::snprintf(key, sizeof(key), "%s with %s, %s, %s%s%s", effect.pixel.name, effect.vertex.name, NameOf(mixing),
                  NameOf(effect.place), placed ? " in its place" : "", sameLens ? "" : ", through another lens");
    if (!g_sightings.insert(key).second)
    {
        return;
    }
    if (!line)
    {
        VF_LOG_INFO("mop: after the fog, left as it is: %s", key);
        return;
    }
    const float* const curve = g_vertexRows[kCurveRow];
    const float* const colour = g_pixelRows[kFogColourRow];
    VF_LOG_INFO("mop: after the fog, fogged: %s", key);
    VF_LOG_INFO("mop:   at %.1f %.1f %.1f; the game's line %.6f %.3f %.2f %.1f colour %.2f %.2f %.2f, "
                "ours %.6f %.3f %.1f colour %.2f %.2f %.2f",
                place[0], place[1], place[2], curve[0], curve[1], curve[2], curve[3], colour[0], colour[1], colour[2],
                line->curve[0], line->curve[1], line->curve[2], line->colour[0], line->colour[1], line->colour[2]);
}

void FogThisDraw(ID3D11DeviceContext* context)
{
    const DrawnEffect effect = EffectInUse();
    const bool read = effect.takesFog && ReadClientConstants(g_vertexRows, g_pixelRows);
    const bool sameLens = read && SeenThroughTheSameLens();
    const Mixing mixing = MixingOf(context);
    float place[3] = {};
    if (!sameLens)
    {
        g_tally.otherLens += read ? 1 : 0;
        g_tally.left += read ? 0 : 1;
        NoteSighting(effect, mixing, !read, place, false, nullptr);
        EndEffectDraws(context);
        return;
    }
    const bool placed = PlaceOfTheModel(effect, place);
    const EffectFogLine line = placed ? LineToModel(place) : LineAcrossTheScreen();
    NoteSighting(effect, mixing, true, place, placed, &line);
    std::memcpy(g_vertexRows[kCurveRow], line.curve, sizeof(line.curve));
    ColourFor(mixing, line.colour, g_pixelRows[kFogColourRow]);
    Bind(context, g_vertex, true, g_vertexRows);
    Bind(context, g_pixel, false, g_pixelRows);
    ++g_tally.fogged;
    g_tally.placed += placed ? 1 : 0;
}

void Report()
{
    std::string moments;
    for (Moment& moment : g_moments)
    {
        if (moment.frames > 0)
        {
            char entry[80];
            std::snprintf(entry, sizeof(entry), " %s %u,", moment.name, moment.frames);
            moments += entry;
            moment.frames = 0;
        }
    }
    const double frames = static_cast<double>(g_tally.frames);
    VF_LOG_INFO("mop: the fog was drawn before the effects in %u of %u frames, at%s in water %u, refused %u, %.1f "
                "searches a frame, %.1f draws skipped",
                g_tally.found, g_tally.wanted, moments.empty() ? " no moment," : moments.c_str(), g_tally.inWater,
                g_tally.refused, g_tally.searches / frames, g_tally.skipped / frames);
    VF_LOG_INFO("mop:   a frame: %.1f draws fogged by themselves, %.1f of them in their place, %.1f left, %.1f of "
                "another lens, %.3f ms of the processor",
                g_tally.fogged / frames, g_tally.placed / frames, g_tally.left / frames, g_tally.otherLens / frames,
                g_tally.seconds * 1000.0 / frames);
    std::string asked;
    for (const auto& [rva, count] : g_askedFrom)
    {
        char entry[40];
        std::snprintf(entry, sizeof(entry), " %llX %.1f,", static_cast<unsigned long long>(rva), count / frames);
        asked += entry;
    }
    VF_LOG_INFO("mop:   see-through draws up to that moment, by the place that asked for them:%s",
                asked.empty() ? " none" : asked.c_str());
    g_askedFrom.clear();
    g_tally = {};
}
}

void KeepFogForEffects(const FogConstants& fog, const ZoneFog& zone)
{
    MeasureFogForEffects(fog, zone);
    g_lens[0] = fog.projection[0];
    g_lens[1] = fog.projection[1];
    const float* const axes[3] = {fog.right, fog.up, fog.forward};
    for (int axis = 0; axis < 3; ++axis)
    {
        g_viewShift[axis] =
            -(axes[axis][0] * fog.camera[0] + axes[axis][1] * fog.camera[1] + axes[axis][2] * fog.camera[2]);
    }
    g_fogKept = true;
}

void BeforeEffectDraw(ID3D11DeviceContext* context)
{
    if (g_search == Search::GivenUp || DepthSelectionSuspended() || !EffectsKeepTheirOwnFog() ||
        GlowStepFollows() || AwaitingInterface())
    {
        return;
    }
    const LONGLONG started = Ticks();
    if (g_search == Search::Looking)
    {
        LookForTheMoment(context);
    }
    if (g_search == Search::Fogged)
    {
        FogThisDraw(context);
    }
    g_tally.seconds += SecondsSince(started);
}

void EndEffectDraws(ID3D11DeviceContext* context)
{
    Unbind(context, g_vertex, true);
    Unbind(context, g_pixel, false);
}

void FinishEffectFrame(ID3D11DeviceContext* context)
{
    EndEffectDraws(context);
    if (EffectsKeepTheirOwnFog())
    {
        ++g_tally.frames;
        g_tally.wanted += g_fogUsual ? 1 : 0;
        g_tally.searches += g_searches;
        g_framesMissed = g_search == Search::Fogged || !g_fogUsual ? 0 : g_framesMissed + 1;
        if (g_tally.frames >= kReportFrames)
        {
            Report();
        }
    }
    g_fogUsual = g_fogKept;
    g_fogKept = false;
    g_search = Search::Looking;
    g_searches = 0;
}
}
