#include "frame_inputs.h"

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

FrameInputs g_current;
FrameInputs g_latched;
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
    VF_LOG_INFO("mop:   light %.4f %.4f %.4f, elevation %.3f", in.lightDirection[0], in.lightDirection[1],
                in.lightDirection[2],
                std::asin(std::fmax(-1.0f, std::fmin(1.0f, in.lightDirection[2]))) * kDegrees);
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
    ++g_matches;
    if (!g_current.valid || !SameCamera(inputs, g_current))
    {
        ++g_variants;
    }
    g_current = inputs;
}

void LatchFrameInputs()
{
    g_latched = g_current;
    if (g_matches == 0)
    {
        ++g_missedLatches;
    }
}

void FinishInputFrame()
{
    Report();
    g_framesSinceMatch = g_matches > 0 ? 0 : g_framesSinceMatch + 1;
    if (g_framesSinceMatch > kLongestStale)
    {
        g_current.valid = false;
        g_latched.valid = false;
    }
    g_matches = 0;
    g_variants = 0;
}

const FrameInputs* InputsForSceneDepth()
{
    return g_latched.valid ? &g_latched : nullptr;
}
}
