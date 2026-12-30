#include "frame_inputs.h"

#include "input_watch.h"
#include "matrix_shapes.h"
#include "world_state.h"
#include "../log.h"

#include <windows.h>

#include <cmath>
#include <cstring>

namespace mop
{
namespace
{
constexpr unsigned kLightDirection = 16;
constexpr unsigned kView = 80;
constexpr unsigned kProjection = 144;
constexpr unsigned kViewProjection = 208;
constexpr unsigned kCamera = 272;
constexpr unsigned kFarFog = 288;
constexpr unsigned kFarFogColour = 304;
constexpr unsigned kNearFog = 320;
constexpr unsigned kNearFogColour = 336;
constexpr float kProductTolerance = 1.0e-3f;
constexpr float kUnitTolerance = 2.0e-3f;
constexpr float kAspectTolerance = 0.01f;
constexpr ULONGLONG kReportSpacingMs = 5000;
constexpr unsigned kReportLimit = 240;
constexpr unsigned kLongestStale = 60;
constexpr float kDegrees = 57.29578f;
constexpr unsigned kProjectionSearchStart = 48;
constexpr unsigned kProjectionSearchEnd = 512;
constexpr float kLeastCameraDistance = 1.0f;
constexpr unsigned kMostSightings = 8;
constexpr float kSameCamera = 0.01f;
constexpr float kSameView = 1.0e-4f;
constexpr float kSameColour = 0.006f;
constexpr float kSameLens = 1.0e-3f;
constexpr float kSameLight = 0.996f;
constexpr unsigned kConfirmingWrites = 30;
constexpr float kLeastLevelLook = 1.0e-3f;
constexpr float kAgreeingPosition = 0.05f;
constexpr float kAgreeingView = 5.0e-3f;
constexpr float kAgreementShare = 0.05f;
constexpr float kTrustedAgreement = 0.8f;
constexpr float kUnknownFogColour[4] = {0.45f, 0.52f, 0.56f, 1.0f};

struct CameraSighting
{
    float rows[12] = {};
    float view[4][4] = {};
    float projection[4][4] = {};
    float camera[3] = {};
    unsigned writes = 0;
};

enum class ProjectionFind
{
    None,
    Wrong,
    Right
};

FrameInputs g_current;
FrameInputs g_latched;
FrameInputs g_known;
CameraSighting g_sightings[kMostSightings];
CameraSighting g_previous;
unsigned g_sightingCount = 0;
unsigned g_borrowedFrames = 0;
unsigned g_comparedFrames = 0;
unsigned g_differingFrames = 0;
unsigned g_laggingFrames = 0;
unsigned g_colourMoves = 0;
float g_clientAgreement = 0.0f;
unsigned g_clientCompared = 0;
unsigned g_clientAgreed = 0;
unsigned g_clientStoodIn = 0;
unsigned g_clientOverruled = 0;
unsigned g_mirroredWrites = 0;
bool g_clientUsed = false;
bool g_lightKnown = false;
float g_light[3] = {};
float g_lightCandidate[3] = {};
unsigned g_candidateWrites = 0;
unsigned g_refusedLights = 0;
float g_aspect = 0.0f;
unsigned g_matches = 0;
unsigned g_variants = 0;
unsigned g_reports = 0;
unsigned g_missedLatches = 0;
unsigned g_framesSinceMatch = 0;
ULONGLONG g_nextReport = 0;

float ReadFloat(const unsigned char* data, unsigned offset)
{
    float value;
    std::memcpy(&value, data + offset, sizeof(value));
    return value;
}

bool Near(float value, float wanted, float tolerance)
{
    return std::fabs(value - wanted) < tolerance;
}

bool WorthReading(const unsigned char* mapped)
{
    return ReadFloat(mapped, kProjection + 44) == 1.0f && ReadFloat(mapped, kProjection + 60) == 0.0f &&
           ReadFloat(mapped, kView + 60) == 1.0f && ReadFloat(mapped, kCamera + 12) == 1.0f;
}

bool Decode(const unsigned char* data, FrameInputs& inputs)
{
    float product[4][4];
    std::memcpy(inputs.view, data + kView, sizeof(inputs.view));
    std::memcpy(inputs.projection, data + kProjection, sizeof(inputs.projection));
    std::memcpy(product, data + kViewProjection, sizeof(product));

    for (int row = 0; row < 4; ++row)
    {
        for (int column = 0; column < 4; ++column)
        {
            float expected = 0.0f;
            for (int inner = 0; inner < 4; ++inner)
            {
                expected += inputs.view[row][inner] * inputs.projection[inner][column];
            }
            if (!Near(product[row][column], expected, kProductTolerance))
            {
                return false;
            }
        }
    }

    for (int column = 0; column < 3; ++column)
    {
        const float length = inputs.view[0][column] * inputs.view[0][column] +
                             inputs.view[1][column] * inputs.view[1][column] +
                             inputs.view[2][column] * inputs.view[2][column];
        if (!Near(length, 1.0f, kUnitTolerance))
        {
            return false;
        }
    }

    const float horizontal = inputs.projection[0][0];
    const float vertical = inputs.projection[1][1];
    if (!(horizontal > 0.05f) || !(inputs.projection[3][2] < 0.0f) ||
        !Near(vertical / horizontal, g_aspect, kAspectTolerance))
    {
        return false;
    }

    std::memcpy(inputs.camera, data + kCamera, sizeof(inputs.camera));
    std::memcpy(inputs.lightDirection, data + kLightDirection, sizeof(inputs.lightDirection));
    std::memcpy(inputs.farFog, data + kFarFog, sizeof(inputs.farFog));
    std::memcpy(inputs.farFogColour, data + kFarFogColour, sizeof(inputs.farFogColour));
    std::memcpy(inputs.nearFog, data + kNearFog, sizeof(inputs.nearFog));
    std::memcpy(inputs.nearFogColour, data + kNearFogColour, sizeof(inputs.nearFogColour));
    inputs.valid = true;
    return true;
}

ProjectionFind FindProjection(const unsigned char* data, float projection[4][4])
{
    ProjectionFind result = ProjectionFind::None;
    for (unsigned offset = kProjectionSearchStart; offset + sizeof(Matrix4) <= kProjectionSearchEnd; offset += 16)
    {
        Matrix4 candidate;
        std::memcpy(candidate.m, data + offset, sizeof(candidate.m));
        if (!LooksLikeProjection(candidate))
        {
            continue;
        }
        const bool rowVector = Near(candidate.m[11], 1.0f, kUnitTolerance);
        const float plane = rowVector ? candidate.m[14] : candidate.m[11];
        if (!(candidate.m[0] > 0.05f) || !(plane < 0.0f) ||
            !Near(candidate.m[5] / candidate.m[0], g_aspect, kAspectTolerance))
        {
            result = ProjectionFind::Wrong;
            continue;
        }
        std::memset(projection, 0, 16 * sizeof(float));
        projection[0][0] = candidate.m[0];
        projection[1][1] = candidate.m[5];
        projection[2][2] = candidate.m[10];
        projection[2][3] = 1.0f;
        projection[3][2] = plane;
        return ProjectionFind::Right;
    }
    return result;
}

bool ClientCamera(CameraSighting& sighting)
{
    float look[3];
    if (!ReadClientCamera(sighting.camera, look))
    {
        return false;
    }
    const float level = std::sqrt(look[0] * look[0] + look[1] * look[1]);
    if (level < kLeastLevelLook)
    {
        return false;
    }
    const float right[3] = {look[1] / level, -look[0] / level, 0.0f};
    const float up[3] = {right[1] * look[2], -right[0] * look[2], right[0] * look[1] - right[1] * look[0]};
    for (int axis = 0; axis < 3; ++axis)
    {
        sighting.view[axis][0] = right[axis];
        sighting.view[axis][1] = up[axis];
        sighting.view[axis][2] = look[axis];
    }
    sighting.view[3][3] = 1.0f;
    std::memcpy(sighting.projection, g_known.projection, sizeof(sighting.projection));
    return true;
}

template <typename Viewpoint>
bool SameViewpoint(const CameraSighting& sighting, const Viewpoint& inputs, float place, float turn)
{
    for (int row = 0; row < 3; ++row)
    {
        if (!Near(sighting.camera[row], inputs.camera[row], place))
        {
            return false;
        }
        for (int column = 0; column < 3; ++column)
        {
            if (!Near(sighting.view[row][column], inputs.view[row][column], turn))
            {
                return false;
            }
        }
    }
    return true;
}

const CameraSighting* MostUsedSighting(const CameraSighting* wanted)
{
    const CameraSighting* best = nullptr;
    for (unsigned index = 0; index < g_sightingCount; ++index)
    {
        const CameraSighting& sighting = g_sightings[index];
        if (wanted && !SameViewpoint(*wanted, sighting, kAgreeingPosition, kAgreeingView))
        {
            continue;
        }
        if (!best || sighting.writes > best->writes)
        {
            best = &sighting;
        }
    }
    return best;
}

void CompareSources(const CameraSighting& sighting)
{
    ++g_comparedFrames;
    if (SameViewpoint(sighting, g_current, kSameCamera, kSameView))
    {
        return;
    }
    ++g_differingFrames;
    if (g_previous.writes > 0 && SameViewpoint(g_previous, g_current, kSameCamera, kSameView))
    {
        ++g_laggingFrames;
    }
}

float FarPlane(const float projection[4][4])
{
    return projection[3][2] / (1.0f - projection[2][2]);
}

void WatchSources(const CameraSighting& sighting)
{
    WatchValue("objects' far plane", FarPlane(sighting.projection), 1.0f);
    WatchValue("objects' lens", sighting.projection[1][1], kSameLens);
    WatchValue("frame far plane", FarPlane(g_known.projection), 1.0f);
    WatchValue("frame lens", g_known.projection[1][1], kSameLens);
    WatchValue("cameras per frame", static_cast<float>(g_sightingCount), 0.5f);
}

FrameInputs InputsFrom(const CameraSighting& sighting)
{
    FrameInputs inputs = g_known;
    if (!g_known.valid)
    {
        std::memcpy(inputs.nearFogColour, kUnknownFogColour, sizeof(inputs.nearFogColour));
    }
    std::memcpy(inputs.view, sighting.view, sizeof(inputs.view));
    std::memcpy(inputs.projection, sighting.projection, sizeof(inputs.projection));
    std::memcpy(inputs.camera, sighting.camera, sizeof(inputs.camera));
    inputs.valid = true;
    return inputs;
}

const CameraSighting* SightingOfTheWorld(bool& refuted)
{
    refuted = false;
    const CameraSighting* mostUsed = MostUsedSighting(nullptr);
    CameraSighting client;
    if (!mostUsed || !ClientCamera(client))
    {
        return mostUsed;
    }
    const CameraSighting* agreeing = MostUsedSighting(&client);
    ++g_clientCompared;
    g_clientAgreed += agreeing ? 1 : 0;
    g_clientOverruled += agreeing && agreeing != mostUsed ? 1 : 0;
    g_clientAgreement += ((agreeing ? 1.0f : 0.0f) - g_clientAgreement) * kAgreementShare;
    refuted = !agreeing;
    return agreeing ? agreeing : mostUsed;
}

bool TakeClientCamera()
{
    CameraSighting client;
    if (!g_known.valid || g_clientAgreement < kTrustedAgreement || !ClientCamera(client))
    {
        return false;
    }
    g_latched = InputsFrom(client);
    g_clientUsed = true;
    ++g_clientStoodIn;
    return true;
}

float Dot(const float* left, const float* right)
{
    return left[0] * right[0] + left[1] * right[1] + left[2] * right[2];
}

void KeepTrustedLight(FrameInputs& inputs)
{
    const float* offered = inputs.lightDirection;
    if (!Near(Dot(offered, offered), 1.0f, kUnitTolerance))
    {
        ++g_refusedLights;
    }
    else if (!g_lightKnown || Dot(offered, g_light) > kSameLight)
    {
        g_lightKnown = true;
        g_candidateWrites = 0;
        std::memcpy(g_light, offered, sizeof(g_light));
    }
    else
    {
        g_candidateWrites = Dot(offered, g_lightCandidate) > kSameLight ? g_candidateWrites + 1 : 1;
        std::memcpy(g_lightCandidate, offered, sizeof(g_lightCandidate));
        if (g_candidateWrites >= kConfirmingWrites)
        {
            g_candidateWrites = 0;
            std::memcpy(g_light, offered, sizeof(g_light));
        }
        else
        {
            ++g_refusedLights;
        }
    }
    std::memcpy(inputs.lightDirection, g_light, sizeof(inputs.lightDirection));
}

bool ColourMoved(const FrameInputs& left, const FrameInputs& right)
{
    for (int channel = 0; channel < 3; ++channel)
    {
        if (!Near(left.nearFogColour[channel], right.nearFogColour[channel], kSameColour))
        {
            return true;
        }
    }
    return false;
}

bool SameCamera(const FrameInputs& left, const FrameInputs& right)
{
    return std::memcmp(left.view, right.view, sizeof(left.view)) == 0 &&
           std::memcmp(left.camera, right.camera, sizeof(left.camera)) == 0;
}

void Report()
{
    const ULONGLONG now = GetTickCount64();
    if (g_reports >= kReportLimit || now < g_nextReport || !g_latched.valid)
    {
        return;
    }
    ++g_reports;
    g_nextReport = now + kReportSpacingMs;

    const FrameInputs& in = g_latched;
    VF_LOG_INFO("mop: inputs, camera %.2f %.2f %.2f, forward %.3f %.3f %.3f, %u write(s) and %u camera(s) this frame, "
                "%u copy(s) with inputs from an earlier frame",
                in.camera[0], in.camera[1], in.camera[2], in.view[0][2], in.view[1][2], in.view[2][2], g_matches,
                g_variants, g_missedLatches);
    VF_LOG_INFO("mop:   objects' camera: %u write(s), %u camera(s) this frame; alone in %u frame(s), compared in %u, "
                "the frame buffer differed in %u and was a frame behind in %u; fog colour moved %u time(s)",
                g_previous.writes, g_sightingCount, g_borrowedFrames, g_comparedFrames, g_differingFrames,
                g_laggingFrames, g_colourMoves);
    VF_LOG_INFO("mop:   the game's own camera agreed in %u of %u frame(s), and stood in for %u without another; "
                "it overruled a camera written more often in %u, and %u write(s) held a mirrored camera",
                g_clientAgreed, g_clientCompared, g_clientStoodIn, g_clientOverruled, g_mirroredWrites);
    VF_LOG_INFO("mop:   light %.4f %.4f %.4f, elevation %.3f, %u write(s) refused as no light direction",
                in.lightDirection[0], in.lightDirection[1], in.lightDirection[2],
                std::asin(std::fmax(-1.0f, std::fmin(1.0f, in.lightDirection[2]))) * kDegrees, g_refusedLights);
    VF_LOG_INFO("mop:   far fog %.7f %.4f %.3f colour %.3f %.3f %.3f, near fog %.7f %.4f %.3f colour %.3f %.3f %.3f",
                in.farFog[0], in.farFog[1], in.farFog[2], in.farFogColour[0], in.farFogColour[1], in.farFogColour[2],
                in.nearFog[0], in.nearFog[1], in.nearFog[2], in.nearFogColour[0], in.nearFogColour[1],
                in.nearFogColour[2]);
}
}

void ExpectInputAspect(float aspect)
{
    g_aspect = aspect;
}

void OfferFrameBuffer(const unsigned char* mapped)
{
    if (!WorthReading(mapped))
    {
        return;
    }
    unsigned char data[kFrameBufferBytes];
    std::memcpy(data, mapped, sizeof(data));

    FrameInputs inputs;
    if (!Decode(data, inputs))
    {
        return;
    }
    KeepTrustedLight(inputs);
    ++g_matches;
    if (!g_current.valid || !SameCamera(inputs, g_current))
    {
        ++g_variants;
    }
    if (g_known.valid && ColourMoved(inputs, g_known))
    {
        ++g_colourMoves;
    }
    g_current = inputs;
    g_known = inputs;
}

void OfferCameraBuffer(const unsigned char* mapped)
{
    float rows[12];
    std::memcpy(rows, mapped, sizeof(rows));
    for (unsigned index = 0; index < g_sightingCount; ++index)
    {
        if (std::memcmp(rows, g_sightings[index].rows, sizeof(rows)) == 0)
        {
            ++g_sightings[index].writes;
            return;
        }
    }
    if (g_sightingCount >= kMostSightings)
    {
        return;
    }

    CameraSighting sighting;
    if (!CameraFromColumnView(rows, sighting.camera) || IsIdentityRotation(rows) ||
        std::fabs(sighting.camera[0]) + std::fabs(sighting.camera[1]) + std::fabs(sighting.camera[2]) <
            kLeastCameraDistance)
    {
        return;
    }
    if (!TurnsWorldLeftHanded(rows))
    {
        ++g_mirroredWrites;
        return;
    }
    unsigned char data[kProjectionSearchEnd];
    std::memcpy(data, mapped, sizeof(data));
    const ProjectionFind found = FindProjection(data, sighting.projection);
    if (found == ProjectionFind::Wrong || (found == ProjectionFind::None && !g_known.valid))
    {
        return;
    }
    if (found == ProjectionFind::None)
    {
        std::memcpy(sighting.projection, g_known.projection, sizeof(sighting.projection));
    }
    for (int axis = 0; axis < 3; ++axis)
    {
        for (int column = 0; column < 3; ++column)
        {
            sighting.view[axis][column] = rows[column * 4 + axis];
        }
    }
    sighting.view[3][3] = 1.0f;
    std::memcpy(sighting.rows, rows, sizeof(rows));
    sighting.writes = 1;
    g_sightings[g_sightingCount++] = sighting;
}

void LatchFrameInputs()
{
    bool refuted = false;
    const CameraSighting* sighting = SightingOfTheWorld(refuted);
    if (refuted && TakeClientCamera())
    {
        return;
    }
    if (!sighting)
    {
        if (g_matches == 0 && TakeClientCamera())
        {
            return;
        }
        g_latched = g_current;
        if (g_matches == 0)
        {
            ++g_missedLatches;
        }
        return;
    }
    if (g_matches == 0)
    {
        ++g_borrowedFrames;
    }
    else
    {
        CompareSources(*sighting);
    }
    WatchSources(*sighting);
    g_latched = InputsFrom(*sighting);
    g_previous = *sighting;
}

void FinishInputFrame()
{
    Report();
    g_framesSinceMatch = g_matches > 0 || g_sightingCount > 0 || g_clientUsed ? 0 : g_framesSinceMatch + 1;
    if (g_framesSinceMatch > kLongestStale)
    {
        g_current.valid = false;
        g_latched.valid = false;
    }
    g_matches = 0;
    g_clientUsed = false;
    g_sightingCount = 0;
    g_variants = 0;
}

const FrameInputs* InputsForSceneDepth()
{
    return g_latched.valid ? &g_latched : nullptr;
}
}
