#include "world_state.h"

#include "client_image_18414.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>

namespace mop
{
namespace
{
constexpr int kMinutesPerHour = 60;
constexpr int kHoursPerDay = 24;
constexpr int kMostMapId = 0xFFFF;
constexpr float kMinutesPerDay = 1440.0f;
constexpr float kMillisecondsPerMinute = 60000.0f;
constexpr float kSunShows = 0.2222222f;
constexpr float kSunHides = 0.8194445f;
constexpr float kLeastBodyDistance = 0.01f;
constexpr float kStormScale = 4.0f;
constexpr float kUnitDirection = 1.0e-3f;
constexpr float kLeastSurfaceAbove = 0.01f;
constexpr float kMostSurfaceAbove = 5000.0f;
constexpr int kWaterTypes[] = {1,   2,   5,   6,   9,   10,  13,  14,  17,  41,  61,  81,
                               100, 101, 221, 241, 301, 321, 324, 350, 407, 411, 412, 689};
constexpr int kOpaqueTypes[] = {3,   4,   7,   8,   11,  12,  15,  19,  20, 21,
                                121, 141, 181, 302, 303, 397, 404, 671, 739};

struct RawSky
{
    float dayFraction;
    float storm;
    float centre[3];
    float sun[3];
    float moon[3];
    uint32_t directLight;
    uint32_t ambientLight;
    uint32_t skyColours[5];
    uint32_t sunColour;
    uint32_t oceanColours[2];
    uint32_t riverColours[2];
    float glow;
    float indoorBlend;
    int liquidType;
    float liquidAbove;
    unsigned char inBuilding;
    unsigned char inRoom;
};

int g_minuteOfDay = -1;
ULONGLONG g_minuteStarted = 0;

int ClientInteger(uintptr_t rva)
{
    return *g_clientImage.At<const volatile int>(rva);
}

bool CopySky(RawSky& raw)
{
    __try
    {
        const auto* const* holder = *g_clientImage.At<const unsigned char* const* const volatile>(kSkyRva);
        const unsigned char* sky = holder ? *holder : nullptr;
        if (!sky)
        {
            return false;
        }
        std::memcpy(&raw.dayFraction, sky + kSkyDayFraction, sizeof(raw.dayFraction));
        std::memcpy(&raw.storm, sky + kSkyStorm, sizeof(raw.storm));
        std::memcpy(raw.centre, sky + kSkyCentre, sizeof(raw.centre));
        std::memcpy(raw.sun, sky + kSkySun, sizeof(raw.sun));
        std::memcpy(raw.moon, sky + kSkyMoon, sizeof(raw.moon));
        std::memcpy(&raw.directLight, sky + kSkyDirectLight, sizeof(raw.directLight));
        std::memcpy(&raw.ambientLight, sky + kSkyAmbientLight, sizeof(raw.ambientLight));
        std::memcpy(raw.skyColours, sky + kSkyColours, sizeof(raw.skyColours));
        std::memcpy(&raw.sunColour, sky + kSkySunColour, sizeof(raw.sunColour));
        std::memcpy(raw.oceanColours, sky + kSkyOceanColours, sizeof(raw.oceanColours));
        std::memcpy(raw.riverColours, sky + kSkyRiverColours, sizeof(raw.riverColours));
        std::memcpy(&raw.glow, sky + kSkyGlow, sizeof(raw.glow));
        std::memcpy(&raw.indoorBlend, sky + kSkyIndoorBlend, sizeof(raw.indoorBlend));
        std::memcpy(&raw.liquidType, sky + kSkyLiquid, sizeof(raw.liquidType));
        std::memcpy(&raw.liquidAbove, sky + kSkyLiquidAbove, sizeof(raw.liquidAbove));
        raw.inBuilding = sky[kSkyInBuilding];
        raw.inRoom = sky[kSkyInRoom];
        return true;
    }
    __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER
                                                               : EXCEPTION_CONTINUE_SEARCH)
    {
        return false;
    }
}

bool CopyCamera(float position[3], float direction[3])
{
    __try
    {
        const auto* const* holder = *g_clientImage.At<const unsigned char* const* const volatile>(kSkyRva);
        const unsigned char* sky = holder ? *holder : nullptr;
        if (!sky || *g_clientImage.At<const volatile unsigned char>(kInWorldRva) == 0)
        {
            return false;
        }
        std::memcpy(position, sky + kSkyCentre, 3 * sizeof(float));
        std::memcpy(direction, sky + kSkyLookDirection, 3 * sizeof(float));
        return true;
    }
    __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER
                                                               : EXCEPTION_CONTINUE_SEARCH)
    {
        return false;
    }
}

template <size_t Count>
bool Listed(const int (&types)[Count], int type)
{
    return std::find(std::begin(types), std::end(types), type) != std::end(types);
}

CameraLiquid LiquidOf(int type)
{
    if (Listed(kWaterTypes, type))
    {
        return CameraLiquid::Water;
    }
    return Listed(kOpaqueTypes, type) ? CameraLiquid::Opaque : CameraLiquid::None;
}

float PackedChannel(uint32_t packed, int channel)
{
    return static_cast<float>((packed >> (16 - 8 * channel)) & 0xFF) / 255.0f;
}

float ShareOfMinute(int minuteOfDay)
{
    const ULONGLONG now = GetTickCount64();
    if (minuteOfDay != g_minuteOfDay)
    {
        g_minuteOfDay = minuteOfDay;
        g_minuteStarted = now;
    }
    return std::min(static_cast<float>(now - g_minuteStarted) / kMillisecondsPerMinute, 1.0f);
}
}

bool InWorld()
{
    return g_clientImage.attached() && *g_clientImage.At<const volatile unsigned char>(kInWorldRva) != 0;
}

bool GhostEffectOn()
{
    if (!g_clientImage.attached())
    {
        return false;
    }
    const uintptr_t death = *g_clientImage.At<const volatile uintptr_t>(kDeathEffectRva);
    return death != 0 && *g_clientImage.At<const volatile uintptr_t>(kMainScreenEffectRva) == death;
}

bool ReadWorldState(WorldState& state)
{
    if (!g_clientImage.attached())
    {
        return false;
    }
    state.mapId = ClientInteger(kMapIdRva);
    state.zoneId = ClientInteger(kZoneIdRva);
    state.hour = ClientInteger(kGameHourRva);
    state.minute = ClientInteger(kGameMinuteRva);
    if (state.mapId < 0 || state.mapId > kMostMapId || state.hour < 0 || state.hour >= kHoursPerDay ||
        state.minute < 0 || state.minute >= kMinutesPerHour)
    {
        return false;
    }
    const int minuteOfDay = state.hour * kMinutesPerHour + state.minute;
    state.dayFraction = (static_cast<float>(minuteOfDay) + ShareOfMinute(minuteOfDay)) / kMinutesPerDay;
    return true;
}

bool ReadClientCamera(float position[3], float direction[3])
{
    if (!g_clientImage.attached() || !CopyCamera(position, direction))
    {
        return false;
    }
    const float length =
        direction[0] * direction[0] + direction[1] * direction[1] + direction[2] * direction[2];
    return std::isfinite(position[0] + position[1] + position[2]) && std::fabs(length - 1.0f) < kUnitDirection;
}

bool ReadOwnCharacter(float position[3])
{
    if (!InWorld())
    {
        return false;
    }
    const auto* held = g_clientImage.At<const volatile float>(kOwnCharacterRva);
    for (int axis = 0; axis < 3; ++axis)
    {
        position[axis] = held[axis];
    }
    return std::isfinite(position[0] + position[1] + position[2]);
}

bool ReadSkyState(SkyState& sky)
{
    RawSky raw = {};
    if (!g_clientImage.attached() || !CopySky(raw) || !std::isfinite(raw.storm) || !(raw.dayFraction >= 0.0f) ||
        !(raw.dayFraction <= 1.0f))
    {
        return false;
    }
    sky.dayFraction = raw.dayFraction;
    sky.storm = std::clamp(raw.storm * kStormScale, 0.0f, 1.0f);
    sky.night = raw.dayFraction < kSunShows || raw.dayFraction > kSunHides;
    const float* body = sky.night ? raw.moon : raw.sun;
    const float away[3] = {body[0] - raw.centre[0], body[1] - raw.centre[1], body[2] - raw.centre[2]};
    const float distance = std::sqrt(away[0] * away[0] + away[1] * away[1] + away[2] * away[2]);
    if (!std::isfinite(distance) || distance < kLeastBodyDistance)
    {
        return false;
    }
    for (int axis = 0; axis < 3; ++axis)
    {
        sky.toBody[axis] = away[axis] / distance;
        sky.directLight[axis] = PackedChannel(raw.directLight, axis);
        sky.ambientLight[axis] = PackedChannel(raw.ambientLight, axis);
        sky.sunDisc[axis] = PackedChannel(raw.sunColour, axis);
        for (size_t band = 0; band < std::size(raw.skyColours); ++band)
        {
            sky.skyLight[band][axis] = PackedChannel(raw.skyColours[band], axis);
        }
        for (size_t shade = 0; shade < std::size(raw.oceanColours); ++shade)
        {
            sky.oceanWater[shade][axis] = PackedChannel(raw.oceanColours[shade], axis);
            sky.riverWater[shade][axis] = PackedChannel(raw.riverColours[shade], axis);
        }
    }
    sky.inRoom = raw.inBuilding && raw.inRoom;
    sky.indoors = sky.inRoom && std::isfinite(raw.indoorBlend) ? std::clamp(raw.indoorBlend, 0.0f, 1.0f) : 0.0f;
    sky.liquidType = raw.liquidType;
    sky.liquid = std::isfinite(raw.liquidAbove) ? LiquidOf(raw.liquidType) : CameraLiquid::None;
    sky.surfaceAbove = sky.liquid == CameraLiquid::None
                           ? 0.0f
                           : std::clamp(raw.liquidAbove, kLeastSurfaceAbove, kMostSurfaceAbove);
    sky.glow = std::isfinite(raw.glow) ? std::clamp(raw.glow, 0.0f, 1.0f) : 0.0f;
    return true;
}
}
