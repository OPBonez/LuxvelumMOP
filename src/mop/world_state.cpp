#include "world_state.h"

#include "client_image_18414.h"

#include <algorithm>

namespace mop
{
namespace
{
constexpr int kMinutesPerHour = 60;
constexpr int kHoursPerDay = 24;
constexpr int kMostMapId = 0xFFFF;
constexpr float kMinutesPerDay = 1440.0f;
constexpr float kMillisecondsPerMinute = 60000.0f;

int g_minuteOfDay = -1;
ULONGLONG g_minuteStarted = 0;

int ClientInteger(uintptr_t rva)
{
    return *g_clientImage.At<const volatile int>(rva);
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
}
