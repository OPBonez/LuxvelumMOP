#include "ripple_step.h"

#include "client_image_18414.h"
#include "pass_timer.h"
#include "../log.h"

#include "shaders/mp_ripple_drops.h"
#include "shaders/mp_ripple_none.h"
#include "shaders/mp_ripple_step.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace mop
{
namespace
{
constexpr UINT kConstantSlot = 11;
constexpr int kWindows = 2;
constexpr int kNear = 0;
constexpr int kFar = 1;
constexpr int kMostFootprints = 48;
constexpr uint32_t kMostDiscs = 256;
constexpr float kMostStrength = 2.0f;
constexpr float kMostRainStrength = 6.0f;
constexpr float kSecondsPerMs = 0.001f;

constexpr float kDamping[kWindows] = {0.9774f, 0.97f};
constexpr float kLevelPerStrength[kWindows] = {4.5f, 0.9f};
constexpr float kStandingShare = 0.2f;
constexpr float kFullWakeSpeed = 4.5f;
constexpr double kMotionRampSeconds = 0.3;
constexpr double kPresenceRampSeconds = 0.3;
constexpr double kForgetSeconds = 0.5;
constexpr float kMostSpeed = 40.0f;
constexpr float kPlaceSlack = 0.5f;

constexpr float kClientRadiusShare = 0.1f;
constexpr float kClientRadiusBase = 0.2f;
constexpr float kRadiusShare = 0.34f;
constexpr float kLeastRadius = 0.3f;
constexpr float kMostRadius = 6.0f;
constexpr float kLeastClientStrength = 0.001f;
constexpr float kFullClientStrength = 0.7071f;
constexpr float kClientFullSpeed = 6.0f;

constexpr float kSplashFallSpeed = 5.0f;
constexpr double kSplashWatchSeconds = 0.25;
constexpr double kSplashRestSeconds = 2.0;
constexpr float kSplashRadii = 2.4f;
constexpr float kLeastSplashRadius = 0.75f;
constexpr float kMostSplashRadius = 9.0f;
constexpr float kSplashShare = -0.5f;

struct ClientDisc
{
    float place[3];
    float radius;
    float strength;
    uint32_t period;
};
static_assert(sizeof(ClientDisc) == 0x18, "a disc of the client's ripples");

struct DiscSeen
{
    uintptr_t address;
    int window;
    ClientDisc disc;
};

struct WindowShape
{
    float corner[2] = {};
    float yards[2] = {};
    float texels = 0.0f;
    uint32_t stepMs = 0;
    uint32_t lastMs = 0;
    float blend = 0.0f;
};

struct Unit
{
    uintptr_t address = 0;
    int window = kNear;
    float place[3] = {};
    float velocity[2] = {};
    float stamped[kWindows][2] = {};
    double seenAt = 0.0;
    double activeAt = 0.0;
    double activeSince = 0.0;
    double splashedAt = -1.0e9;
    float radius = 0.0f;
    float immersion = 0.0f;
    float motion = 0.0f;
    float presence = 0.0f;
    bool active = false;
    bool splashed[kWindows] = {true, true};
};

struct DropConstants
{
    float strength;
    float unused[3];
};

struct Constants
{
    float damping;
    uint32_t count;
    float unused[2];
    float paths[kMostFootprints][4];
    float shapes[kMostFootprints][4];
};

float g_strength = 0.5f;
float g_rainStrength = 2.5f;
ID3D11Device* g_device = nullptr;
bool g_failed = false;
ID3D11PixelShader* g_stepShader = nullptr;
ID3D11PixelShader* g_noneShader = nullptr;
ID3D11PixelShader* g_dropShader = nullptr;
ID3D11Buffer* g_buffer = nullptr;
ID3D11Buffer* g_dropBuffer = nullptr;
PassTimer g_timer;

std::vector<Unit> g_units;
std::vector<DiscSeen> g_seen;
bool g_observed = false;
double g_observedAt = 0.0;
uint32_t g_picture[kWindows] = {};
bool g_pictureKnown = false;
uint32_t g_lastMs[kWindows] = {};
int g_stepsLeft[kWindows] = {};
Constants g_constants = {};

unsigned g_steps[kWindows] = {};
unsigned g_left = 0;
unsigned g_replacedDiscs = 0;
unsigned g_drops = 0;
unsigned g_dropDraws = 0;
unsigned g_splashes = 0;
unsigned g_mostUnits = 0;
bool g_shapeLogged = false;

template <typename T>
void SafeRelease(T*& object)
{
    if (object)
    {
        object->Release();
        object = nullptr;
    }
}

double Seconds()
{
    LARGE_INTEGER frequency;
    LARGE_INTEGER now;
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&now);
    return static_cast<double>(now.QuadPart) / static_cast<double>(frequency.QuadPart);
}

int WindowCount()
{
    const uint32_t count = *g_clientImage.At<const volatile uint32_t>(kRippleWindowCountRva);
    return static_cast<int>(std::min<uint32_t>(count, kWindows));
}

uint32_t PictureOf(int window)
{
    return g_clientImage.At<const volatile uint32_t>(kRipplePictureRva)[window];
}

unsigned PassingDiscs()
{
    unsigned count = 0;
    for (int window = 0; window < WindowCount(); ++window)
    {
        count += *g_clientImage.At<const volatile uint32_t>(kRipplePassingDiscsRva + window * kRippleListSize);
    }
    return count;
}

WindowShape ShapeOf(int window)
{
    WindowShape shape;
    const auto* corner = g_clientImage.At<const volatile float>(kRippleCornerRva + window * kRippleCornerSize);
    const auto* yards = g_clientImage.At<const volatile float>(kRippleYardsRva + window * kRippleYardsSize);
    for (int axis = 0; axis < 2; ++axis)
    {
        shape.corner[axis] = corner[axis];
        shape.yards[axis] = yards[axis];
    }
    shape.texels = static_cast<float>(g_clientImage.At<const volatile uint32_t>(kRippleTexelsRva)[window]);
    shape.stepMs = g_clientImage.At<const volatile uint32_t>(kRippleStepRva)[window];
    shape.lastMs = g_clientImage.At<const volatile uint32_t>(kRippleLastStepRva)[window];
    const float blend = g_clientImage.At<const volatile float>(kRippleBlendRva)[window];
    shape.blend = std::clamp(blend, 0.0f, 1.0f);
    return shape;
}

bool Usable(const WindowShape& shape)
{
    return shape.yards[0] > 1.0f && shape.yards[1] > 1.0f && shape.texels >= 1.0f && shape.stepMs > 0 &&
           std::isfinite(shape.corner[0] + shape.corner[1] + shape.yards[0] + shape.yards[1]);
}

unsigned CopyDiscs(int window, DiscSeen* discs, unsigned room)
{
    __try
    {
        const auto* list = g_clientImage.At<const unsigned char>(kRippleUnitDiscsRva + window * kRippleListSize);
        const uint32_t listed = *reinterpret_cast<const volatile uint32_t*>(list);
        const uint32_t count = std::min(listed, kMostDiscs);
        const auto* entries = *reinterpret_cast<const uintptr_t* const volatile*>(list + kRippleListEntries);
        unsigned copied = 0;
        for (uint32_t index = 0; entries && index < count && copied < room; ++index)
        {
            const uintptr_t address = entries[index];
            if (address)
            {
                discs[copied].address = address;
                discs[copied].window = window;
                std::memcpy(&discs[copied].disc, reinterpret_cast<const void*>(address), sizeof(ClientDisc));
                ++copied;
            }
        }
        return copied;
    }
    __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER
                                                               : EXCEPTION_CONTINUE_SEARCH)
    {
        return 0;
    }
}

Unit& UnitOf(uintptr_t address, bool& made)
{
    for (Unit& unit : g_units)
    {
        if (unit.address == address)
        {
            made = false;
            return unit;
        }
    }
    made = true;
    g_units.emplace_back();
    g_units.back().address = address;
    return g_units.back();
}

void Place(Unit& unit, const float* place)
{
    for (int axis = 0; axis < 2; ++axis)
    {
        unit.stamped[kNear][axis] = unit.stamped[kFar][axis] = place[axis];
    }
    unit.motion = 0.0f;
    unit.presence = 0.0f;
}

float Toward(float value, float target, double elapsed, double rampSeconds)
{
    const float most = static_cast<float>(elapsed / rampSeconds);
    return value + std::clamp(target - value, -most, most);
}

float ImmersionFrom(float strength, float speed)
{
    const float speedShare = std::clamp(0.5f * (1.0f + speed / kClientFullSpeed), 0.5f, 1.0f);
    return std::clamp(strength / (kFullClientStrength * speedShare), 0.0f, 1.0f);
}

void WatchFall(Unit& unit, float fallSpeed, double now)
{
    if (fallSpeed > kSplashFallSpeed && now - unit.activeSince <= kSplashWatchSeconds &&
        now - unit.splashedAt >= kSplashRestSeconds)
    {
        unit.splashedAt = now;
        unit.splashed[kNear] = unit.splashed[kFar] = false;
        ++g_splashes;
    }
}

void Follow(Unit& unit, const DiscSeen& seen, bool made, double now, double elapsed)
{
    const ClientDisc& disc = seen.disc;
    const bool active = disc.strength > kLeastClientStrength;
    unit.window = seen.window;
    unit.seenAt = now;
    float speed = 0.0f;
    unit.velocity[0] = unit.velocity[1] = 0.0f;
    if (active)
    {
        const float travelled = std::hypot(disc.place[0] - unit.place[0], disc.place[1] - unit.place[1]);
        const double since = std::max(now - unit.activeAt, elapsed);
        const bool jumped = made || travelled > kMostSpeed * static_cast<float>(since) + kPlaceSlack;
        if (jumped)
        {
            Place(unit, disc.place);
        }
        if (!unit.active || jumped)
        {
            unit.activeSince = now;
        }
        else if (elapsed > 0.0)
        {
            speed = travelled / static_cast<float>(elapsed);
            for (int axis = 0; axis < 2; ++axis)
            {
                unit.velocity[axis] = (disc.place[axis] - unit.place[axis]) / static_cast<float>(elapsed);
            }
            WatchFall(unit, (unit.place[2] - disc.place[2]) / static_cast<float>(elapsed), now);
        }
        std::copy(disc.place, disc.place + 3, unit.place);
        const float body = std::max(disc.radius - kClientRadiusBase, 0.0f) / kClientRadiusShare;
        unit.radius = std::clamp(kRadiusShare * body, kLeastRadius, kMostRadius);
        unit.immersion = ImmersionFrom(disc.strength, speed);
        unit.activeAt = now;
    }
    unit.active = active;
    unit.motion = Toward(unit.motion, std::min(speed / kFullWakeSpeed, 1.0f), elapsed, kMotionRampSeconds);
    unit.presence = Toward(unit.presence, active ? 1.0f : 0.0f, elapsed, kPresenceRampSeconds);
}

void NoteSteps(int window, const WindowShape& shape)
{
    const uint32_t passed = shape.lastMs - g_lastMs[window];
    g_stepsLeft[window] = static_cast<int>(std::clamp<uint32_t>(passed / std::max(shape.stepMs, 1u), 1u, 2u));
    g_lastMs[window] = shape.lastMs;
}

void Observe()
{
    const double now = Seconds();
    const double elapsed = std::clamp(now - g_observedAt, 0.0, kForgetSeconds);
    g_observedAt = now;
    g_observed = true;
    g_seen.resize(kWindows * kMostDiscs);
    unsigned count = 0;
    for (int window = 0; window < WindowCount(); ++window)
    {
        count += CopyDiscs(window, g_seen.data() + count, static_cast<unsigned>(g_seen.size()) - count);
    }
    for (unsigned index = 0; index < count; ++index)
    {
        const ClientDisc& disc = g_seen[index].disc;
        if (!std::isfinite(disc.place[0] + disc.place[1] + disc.place[2] + disc.radius + disc.strength))
        {
            continue;
        }
        bool made = false;
        Unit& unit = UnitOf(g_seen[index].address, made);
        Follow(unit, g_seen[index], made, now, elapsed);
    }
    for (Unit& unit : g_units)
    {
        if (unit.seenAt != now)
        {
            unit.active = false;
            unit.velocity[0] = unit.velocity[1] = 0.0f;
            unit.motion = Toward(unit.motion, 0.0f, elapsed, kMotionRampSeconds);
            unit.presence = Toward(unit.presence, 0.0f, elapsed, kPresenceRampSeconds);
        }
    }
    g_units.erase(std::remove_if(g_units.begin(), g_units.end(),
                                 [now](const Unit& unit) { return now - unit.seenAt > kForgetSeconds; }),
                  g_units.end());
}

bool Inside(const WindowShape& shape, const Unit& unit)
{
    for (int axis = 0; axis < 2; ++axis)
    {
        const float across = unit.place[axis] - shape.corner[axis];
        if (across < -unit.radius || across > shape.yards[axis] + unit.radius)
        {
            return false;
        }
    }
    return true;
}

void Add(const WindowShape& shape, const float* from, const float* to, float radius, float level, bool held)
{
    if (g_constants.count >= kMostFootprints)
    {
        return;
    }
    const float scale[2] = {shape.texels / shape.yards[0], shape.texels / shape.yards[1]};
    float* path = g_constants.paths[g_constants.count];
    float* form = g_constants.shapes[g_constants.count];
    for (int axis = 0; axis < 2; ++axis)
    {
        path[axis] = (from[axis] - shape.corner[axis]) * scale[axis];
        path[axis + 2] = (to[axis] - shape.corner[axis]) * scale[axis];
    }
    form[0] = 1.0f / std::max(radius * scale[0], 1.0f);
    form[1] = level;
    form[2] = held ? 1.0f : 0.0f;
    form[3] = 0.0f;
    ++g_constants.count;
}

void AddUnit(int window, const WindowShape& shape, Unit& unit, int stepsLeft)
{
    float* stamped = unit.stamped[window];
    const float from[2] = {stamped[0], stamped[1]};
    const float sinceStep = shape.blend * static_cast<float>(shape.stepMs) * kSecondsPerMs;
    for (int axis = 0; axis < 2; ++axis)
    {
        const float reached = unit.place[axis] - unit.velocity[axis] * sinceStep;
        stamped[axis] += (reached - stamped[axis]) / static_cast<float>(std::max(stepsLeft, 1));
    }
    const float strength = g_strength * kLevelPerStrength[window];
    const float level = strength * unit.immersion * unit.presence *
                        (kStandingShare + (1.0f - kStandingShare) * unit.motion);
    if (unit.presence > 0.0f && level > 0.0f)
    {
        Add(shape, from, stamped, unit.radius, level, true);
    }
    if (!unit.splashed[window] && strength > 0.0f)
    {
        unit.splashed[window] = true;
        const float radius = std::clamp(kSplashRadii * unit.radius, kLeastSplashRadius, kMostSplashRadius);
        Add(shape, stamped, stamped, radius, strength * kSplashShare, false);
    }
}

void FillStep(ID3D11DeviceContext* context, int window, const WindowShape& shape)
{
    if (!g_observed)
    {
        Observe();
    }
    if (g_stepsLeft[window] <= 0)
    {
        NoteSteps(window, shape);
    }
    g_constants.damping = kDamping[window];
    g_constants.count = 0;
    const WindowShape nearest = window == kFar ? ShapeOf(kNear) : shape;
    for (Unit& unit : g_units)
    {
        const bool takes = window == kNear ? Inside(shape, unit)
                                           : unit.window == kFar && !Inside(nearest, unit) && Inside(shape, unit);
        if (takes)
        {
            AddUnit(window, shape, unit, g_stepsLeft[window]);
        }
        else
        {
            std::copy(unit.place, unit.place + 2, unit.stamped[window]);
            unit.splashed[window] = true;
        }
    }
    --g_stepsLeft[window];
    ++g_steps[window];
    g_mostUnits = std::max(g_mostUnits, g_constants.count);
    context->UpdateSubresource(g_buffer, 0, nullptr, &g_constants, 0, 0);
    context->PSSetConstantBuffers(kConstantSlot, 1, &g_buffer);
}

int WindowBeingDrawn()
{
    int changed = -1;
    int changes = 0;
    for (int window = 0; window < WindowCount(); ++window)
    {
        const uint32_t picture = PictureOf(window);
        if (g_pictureKnown && picture != g_picture[window])
        {
            changed = window;
            ++changes;
        }
        g_picture[window] = picture;
    }
    g_pictureKnown = true;
    return changes == 1 ? changed : -1;
}

bool EnsureResources(ID3D11DeviceContext* context)
{
    ID3D11Device* device = nullptr;
    context->GetDevice(&device);
    device->Release();
    if (device == g_device)
    {
        return !g_failed;
    }
    SafeRelease(g_stepShader);
    SafeRelease(g_noneShader);
    SafeRelease(g_dropShader);
    SafeRelease(g_buffer);
    SafeRelease(g_dropBuffer);
    g_timer.Release();
    g_device = device;
    D3D11_BUFFER_DESC shape = {};
    shape.ByteWidth = sizeof(Constants);
    shape.Usage = D3D11_USAGE_DEFAULT;
    shape.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_BUFFER_DESC dropShape = shape;
    dropShape.ByteWidth = sizeof(DropConstants);
    dropShape.Usage = D3D11_USAGE_IMMUTABLE;
    const DropConstants drops = {g_rainStrength, {}};
    const D3D11_SUBRESOURCE_DATA dropData = {&drops, 0, 0};
    g_failed =
        FAILED(device->CreateBuffer(&shape, nullptr, &g_buffer)) ||
        FAILED(device->CreateBuffer(&dropShape, &dropData, &g_dropBuffer)) ||
        FAILED(device->CreatePixelShader(g_mp_ripple_drops, sizeof(g_mp_ripple_drops), nullptr, &g_dropShader)) ||
        FAILED(device->CreatePixelShader(g_mp_ripple_step, sizeof(g_mp_ripple_step), nullptr, &g_stepShader)) ||
        FAILED(device->CreatePixelShader(g_mp_ripple_none, sizeof(g_mp_ripple_none), nullptr, &g_noneShader));
    if (g_failed)
    {
        VF_LOG_ERROR("mop: the shaders for the ripples could not be made, the game's own stay");
    }
    return !g_failed;
}

void LogShape(ID3D11DeviceContext* context)
{
    if (g_shapeLogged)
    {
        return;
    }
    g_shapeLogged = true;
    D3D11_RENDER_TARGET_VIEW_DESC target = {};
    ID3D11RenderTargetView* view = nullptr;
    context->OMGetRenderTargets(1, &view, nullptr);
    if (view)
    {
        view->GetDesc(&target);
        view->Release();
    }
    for (int window = 0; window < WindowCount(); ++window)
    {
        const WindowShape shape = ShapeOf(window);
        VF_LOG_INFO("mop: ripple window %d is %.1f by %.1f yd with %.0f points a side, a step every %u ms, format %d",
                    window, shape.yards[0], shape.yards[1], shape.texels, shape.stepMs,
                    static_cast<int>(target.Format));
    }
}

ID3D11PixelShader* SpreadShader(ID3D11DeviceContext* context, bool ours)
{
    const int window = WindowBeingDrawn();
    if (!ours || window < 0)
    {
        g_left += ours ? 1 : 0;
        return nullptr;
    }
    const WindowShape shape = ShapeOf(window);
    if (!Usable(shape))
    {
        ++g_left;
        return nullptr;
    }
    LogShape(context);
    FillStep(context, window, shape);
    g_timer.Begin(context);
    return g_stepShader;
}
}

void UpdateRippleStep(const RippleSettings& settings)
{
    const float strength = settings.strength;
    const float rainStrength = settings.rainStrength;
    g_strength = std::isfinite(strength) ? std::clamp(strength, 0.0f, kMostStrength) : 0.5f;
    g_rainStrength = std::isfinite(rainStrength) ? std::clamp(rainStrength, 0.0f, kMostRainStrength) : 2.5f;
}

void ConfigureRippleStep(const RippleSettings& settings)
{
    UpdateRippleStep(settings);
    VF_LOG_INFO("mop: ripples of units in the water, strength %.2f; rings of rain %.2f times the game's", g_strength,
                g_rainStrength);
}

ID3D11PixelShader* RippleShaderFor(ID3D11DeviceContext* context, RippleShader kind, bool ours)
{
    if (kind == RippleShader::None || !g_clientImage.attached() || !EnsureResources(context))
    {
        return nullptr;
    }
    if (kind == RippleShader::Spread)
    {
        return SpreadShader(context, ours);
    }
    const unsigned passing = PassingDiscs();
    g_drops += passing;
    g_dropDraws += passing ? 1 : 0;
    if (!ours)
    {
        return nullptr;
    }
    if (passing)
    {
        context->PSSetConstantBuffers(kConstantSlot, 1, &g_dropBuffer);
        return g_dropShader;
    }
    ++g_replacedDiscs;
    return g_noneShader;
}

void EndRippleDraw(ID3D11DeviceContext* context)
{
    g_timer.End(context);
}

void FinishRippleFrame()
{
    g_observed = false;
    g_stepsLeft[kNear] = g_stepsLeft[kFar] = 0;
}

void ReportRippleStep()
{
    if (g_dropDraws > 0)
    {
        VF_LOG_INFO("mop:   rain dropped %u ring(s) on the water in %u draw(s), %.2f times the game's strength",
                    g_drops, g_dropDraws, g_rainStrength);
    }
    g_drops = 0;
    g_dropDraws = 0;
    if (g_steps[kNear] + g_steps[kFar] + g_left == 0)
    {
        return;
    }
    unsigned timed = 0;
    const float milliseconds = g_timer.TakeMilliseconds(timed);
    VF_LOG_INFO("mop:   our ripples in %u near and %u far step(s), %u left to the game; at most %u unit(s) at once, "
                "%u splash(es), %u draw(s) of the game's own rings left out; a step takes %.3f ms over %u",
                g_steps[kNear], g_steps[kFar], g_left, g_mostUnits, g_splashes, g_replacedDiscs, milliseconds, timed);
    g_steps[kNear] = g_steps[kFar] = 0;
    g_left = 0;
    g_mostUnits = 0;
    g_splashes = 0;
    g_replacedDiscs = 0;
}
}
