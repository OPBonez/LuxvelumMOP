#include "world_lamps.h"

#include "client_image_18414.h"
#include "lamp_data.h"
#include "world_state.h"
#include "../local_light_stabiliser.h"
#include "../log.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>

namespace mop
{
namespace
{
constexpr uint32_t kPointType = 1;
constexpr unsigned kMostBucketLamps = 512;
constexpr unsigned kMostLamps = 8192;
constexpr uintptr_t kLeastAddress = 0x10000;
constexpr uintptr_t kPointerAlignment = 8;
constexpr uintptr_t kLampAlignment = 4;
constexpr uintptr_t kMostAddress = 0x00007FFFFFFF0000ull;
constexpr ULONGLONG kReportSpacingMs = 5000;
constexpr unsigned kDescribedLamps = 3;
constexpr float kPlacedLampRange = 300.0f;
constexpr float kReachShown = 0.875f;
constexpr float kMostPhase = 0.9f;
constexpr float kSameFalloff = 0.05f;

struct ClientLamp
{
    uintptr_t scene;
    uint32_t frameStamp;
    uint32_t type;
    float position[3];
    float viewPosition[3];
    float direction[3];
    float ambient[3];
    float colour[3];
    float specular[3];
    float attenuation[3];
    uint32_t enabled;
    uintptr_t previousLink;
    uintptr_t next;
};

static_assert(sizeof(ClientLamp) == 0x78);
static_assert(offsetof(ClientLamp, type) == 0xC);
static_assert(offsetof(ClientLamp, position) == 0x10);
static_assert(offsetof(ClientLamp, colour) == 0x40);
static_assert(offsetof(ClientLamp, attenuation) == 0x58);
static_assert(offsetof(ClientLamp, enabled) == 0x64);
static_assert(offsetof(ClientLamp, previousLink) == 0x68);
static_assert(offsetof(ClientLamp, next) == 0x70);

LocalLightStabiliser g_stabiliser;
uint32_t g_frame = 0;
unsigned g_tableLamps = 0;
unsigned g_mostTableLamps = 0;
unsigned g_placedNear = 0;
unsigned g_placedLeftOut = 0;
bool g_reportedRoom = false;
bool g_reportedFalloff = false;
uintptr_t g_refusedAddress = 0;
unsigned g_reportedLamps = ~0u;
LocalLightCapture g_reportedCapture = LocalLightCapture::Captured;
ULONGLONG g_nextReport = 0;

template <typename T>
T Read(uintptr_t address)
{
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(value));
    return value;
}

bool Plausible(uintptr_t address, uintptr_t alignment = kPointerAlignment)
{
    return address >= kLeastAddress && address < kMostAddress && address % alignment == 0;
}

LocalLightCapture Refuse(uintptr_t address)
{
    g_refusedAddress = address;
    return LocalLightCapture::DamagedTable;
}

uintptr_t WorldModelScene()
{
    const uintptr_t world = Read<uintptr_t>(g_clientImage.Resolve(kWorldRva));
    return Plausible(world) ? Read<uintptr_t>(world + kWorldModelScene) : 0;
}

LocalLightCapture WalkLamps(const LocalLightCamera& camera, const PointLightUpload& upload, LocalLightInputs& lamps)
{
    const uintptr_t scene = WorldModelScene();
    if (!scene)
    {
        return LocalLightCapture::Captured;
    }
    if (!Plausible(scene))
    {
        return Refuse(scene);
    }
    const uintptr_t buckets = Read<uintptr_t>(scene + kSceneLampBuckets);
    if (!buckets)
    {
        return LocalLightCapture::Captured;
    }
    if (!Plausible(buckets))
    {
        return Refuse(buckets);
    }
    for (unsigned bucket = 0; bucket < kSceneLampBucketCount; ++bucket)
    {
        uintptr_t link = buckets + bucket * sizeof(uintptr_t);
        uintptr_t address = Read<uintptr_t>(link);
        for (unsigned inBucket = 0; address != 0; ++inBucket)
        {
            if (inBucket == kMostBucketLamps || !Plausible(address, kLampAlignment))
            {
                return Refuse(address);
            }
            if (++g_tableLamps > kMostLamps)
            {
                return LocalLightCapture::TableTruncated;
            }
            const ClientLamp lamp = Read<ClientLamp>(address);
            if (lamp.scene != scene || lamp.previousLink != link)
            {
                return Refuse(address);
            }
            if (lamp.type == kPointType && lamp.enabled)
            {
                LocalPointLight found;
                std::memcpy(found.position, lamp.position, sizeof(found.position));
                std::memcpy(found.color, lamp.colour, sizeof(found.color));
                std::memcpy(found.attenuation, lamp.attenuation, sizeof(found.attenuation));
                found.nativeId = address;
                engine::SelectLocalPointLightInView(lamps, found, camera, upload);
            }
            link = address + offsetof(ClientLamp, next);
            address = lamp.next;
        }
    }
    return WorldModelScene() == scene && Read<uintptr_t>(scene + kSceneLampBuckets) == buckets
               ? LocalLightCapture::Captured
               : LocalLightCapture::TableChanged;
}

LocalLightCapture WalkLampsGuarded(const LocalLightCamera& camera, const PointLightUpload& upload,
                                   LocalLightInputs& lamps)
{
    __try
    {
        return WalkLamps(camera, upload, lamps);
    }
    __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER
                                                               : EXCEPTION_CONTINUE_SEARCH)
    {
        return LocalLightCapture::ReadFault;
    }
}

void AddPlacedLamps(int mapId, bool inRoom, const LocalLightCamera& camera, const PointLightUpload& upload,
                    LocalLightInputs& lamps)
{
    const PlacedLamps placed = LampsOfMap(mapId);
    for (size_t index = 0; index < placed.count; ++index)
    {
        const PlacedLamp& lamp = placed.first[index];
        const float x = lamp.position[0] - camera.position[0];
        const float y = lamp.position[1] - camera.position[1];
        const float z = lamp.position[2] - camera.position[2];
        if (!(x * x + y * y + z * z < kPlacedLampRange * kPlacedLampRange))
        {
            continue;
        }
        if ((lamp.flags & kLampIndoors) != 0 && !inRoom)
        {
            ++g_placedLeftOut;
            continue;
        }
        ++g_placedNear;
        LocalPointLight found;
        std::memcpy(found.position, lamp.position, sizeof(found.position));
        std::memcpy(found.color, lamp.colour, sizeof(found.color));
        std::memcpy(found.attenuation, kLampFalloff, sizeof(found.attenuation));
        found.nativeId = index + 1;
        engine::SelectLocalPointLightInView(lamps, found, camera, upload);
    }
}

LocalLightCamera CameraOf(const FrameInputs& inputs)
{
    LocalLightCamera camera;
    std::memcpy(camera.position, inputs.camera, sizeof(camera.position));
    for (int row = 0; row < 3; ++row)
    {
        for (int column = 0; column < 3; ++column)
        {
            camera.cameraRelativeView[row * 4 + column] = inputs.view[row][column];
        }
    }
    camera.glProjection[0] = inputs.projection[0][0];
    camera.glProjection[5] = inputs.projection[1][1];
    camera.glProjection[14] = inputs.projection[3][2] / inputs.projection[2][2];
    return camera;
}

bool UsualFalloff(const LocalPointLight& lamp)
{
    return std::fabs(lamp.attenuation[0] - kLampFalloff[0]) <= kSameFalloff &&
           std::fabs(lamp.attenuation[1] - kLampFalloff[1]) <= kSameFalloff * kLampFalloff[1] &&
           std::fabs(lamp.attenuation[2] - kLampFalloff[2]) <= kSameFalloff * kLampFalloff[2];
}

void NoteFalloff(const LocalPointLight& lamp)
{
    if (!g_reportedFalloff && !UsualFalloff(lamp))
    {
        g_reportedFalloff = true;
        VF_LOG_INFO("mop: a lamp with falloff %.3f %.3f %.4f glows with the usual one", lamp.attenuation[0],
                    lamp.attenuation[1], lamp.attenuation[2]);
    }
}

float DistanceTo(const LocalPointLight& lamp, const float* camera)
{
    const float x = lamp.position[0] - camera[0];
    const float y = lamp.position[1] - camera[1];
    const float z = lamp.position[2] - camera[2];
    return std::sqrt(x * x + y * y + z * z);
}

void Report(const LocalLightInputs& lamps, const FrameInputs& inputs, bool inRoom, const LampScattering& scattering)
{
    const ULONGLONG now = GetTickCount64();
    const bool changed = lamps.pointLightCount != g_reportedLamps || lamps.capture != g_reportedCapture ||
                         inRoom != g_reportedRoom;
    if (now < g_nextReport || !(changed || lamps.pointLightCount > 0))
    {
        return;
    }
    g_nextReport = now + kReportSpacingMs;
    g_reportedLamps = lamps.pointLightCount;
    g_reportedCapture = lamps.capture;
    g_reportedRoom = inRoom;
    VF_LOG_INFO("mop: lamps: %u glow in the fog of %u in view and %u in the game's table (at most %u), %u merged; %s; "
                "intensity %.2f, reach x%.2f, gain %.2f, phase %.2f",
                lamps.pointLightCount, lamps.candidateCount, g_tableLamps, g_mostTableLamps, lamps.mergedTwins,
                engine::LocalLightCaptureName(lamps.capture), scattering.intensity, scattering.reach, scattering.gain,
                scattering.phase);
    VF_LOG_INFO("mop:   %u placed lamps within %.0f yd, %u more in rooms, the camera is %s", g_placedNear,
                kPlacedLampRange, g_placedLeftOut, inRoom ? "in a room" : "outdoors");
    if (lamps.capture == LocalLightCapture::DamagedTable)
    {
        VF_LOG_ERROR("mop:   the lamp at %p was refused, after %u good ones", reinterpret_cast<void*>(g_refusedAddress),
                    g_tableLamps);
    }
    for (unsigned index = 0; index < std::min(lamps.pointLightCount, kDescribedLamps); ++index)
    {
        const LocalPointLight& lamp = lamps.pointLights[index];
        VF_LOG_INFO("mop:   lamp at %.1f %.1f %.1f, %.1f yd away, colour %.2f %.2f %.2f, linear %.3f %.3f %.3f, falloff "
                    "%.2f %.2f %.3f, reaches %.0f yd",
                    lamp.position[0], lamp.position[1], lamp.position[2], DistanceTo(lamp, inputs.camera),
                    lamp.color[0], lamp.color[1], lamp.color[2], lamp.uploadedColor[0], lamp.uploadedColor[1],
                    lamp.uploadedColor[2], lamp.attenuation[0], lamp.attenuation[1], lamp.attenuation[2], lamp.cutoff);
    }
}
}

float LampPhase(const LampScattering& scattering)
{
    return std::clamp(scattering.phase, -kMostPhase, kMostPhase);
}

unsigned GatherLamps(const FrameInputs& inputs, bool inRoom, double seconds, const LampScattering& scattering,
                     const LampTable& table, LampConstants& constants)
{
    constants = {};
    WorldState world;
    if (!(scattering.intensity > 0.0f) || !(scattering.reach > 0.0f) || !ReadWorldState(world))
    {
        return 0;
    }
    PointLightUpload upload;
    upload.intensity = scattering.intensity;
    upload.reach = scattering.reach;
    const LocalLightCamera camera = CameraOf(inputs);
    LocalLightInputs lamps;
    g_tableLamps = 0;
    g_placedNear = 0;
    g_placedLeftOut = 0;
    const LocalLightCapture capture = WalkLampsGuarded(camera, upload, lamps);
    if (!engine::CapturedLightsUsable(capture))
    {
        lamps = {};
    }
    lamps.capture = LocalLightCapture::Captured;
    AddPlacedLamps(world.mapId, inRoom, camera, upload, lamps);
    g_mostTableLamps = std::max(g_mostTableLamps, g_tableLamps);
    engine::MergeTwinPointLights(lamps, camera.position, upload.reach);
    engine::KeepStrongestCandidates(lamps);
    g_stabiliser.Step(camera, world.mapId, ++g_frame, seconds, lamps);
    lamps.capture = capture;

    constants.control[0] = static_cast<float>(lamps.pointLightCount);
    constants.control[1] = table.mostLight;
    constants.control[2] = table.leastMoment;
    constants.control[3] = table.momentRange;
    for (unsigned index = 0; index < lamps.pointLightCount; ++index)
    {
        const LocalPointLight& lamp = lamps.pointLights[index];
        for (int axis = 0; axis < 3; ++axis)
        {
            constants.lamps[index][0][axis] = lamp.position[axis] - inputs.camera[axis];
            constants.lamps[index][1][axis] = lamp.uploadedColor[axis] * scattering.gain;
        }
        const float reach = lamp.cutoff * kReachShown;
        const float distance = DistanceTo(lamp, inputs.camera);
        constants.lamps[index][0][3] = reach * reach;
        constants.lamps[index][1][3] = distance * distance;
        NoteFalloff(lamp);
    }
    Report(lamps, inputs, inRoom, scattering);
    return lamps.pointLightCount;
}
}
