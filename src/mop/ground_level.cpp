#include "ground_level.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace mop
{
namespace
{
constexpr float kNearest = 3.0f;
constexpr float kFarthest = 60.0f;
constexpr size_t kFewestTexels = 40;
constexpr float kLowShare = 0.2f;
constexpr float kAssumedCameraHeight = 6.0f;
constexpr float kSettleSeconds = 3.0f;
constexpr float kJump = 60.0f;

FrameInputs g_inputs;
DepthRange g_range;
std::vector<float> g_heights;
bool g_known = false;
bool g_started = false;
float g_measured = 0.0f;
float g_level = 0.0f;
}

void BeginGroundSample(const FrameInputs& inputs, const DepthRange& range)
{
    g_inputs = inputs;
    g_range = range;
    g_heights.clear();
}

void AddGroundTexel(float depth, float across, float down)
{
    const float world = (depth - g_range.nearest) / (g_range.farthest - g_range.nearest);
    const float gap = world - g_inputs.projection[2][2];
    if (world >= 1.0f || gap > -1.0e-6f)
    {
        return;
    }
    const float distance = g_inputs.projection[3][2] / gap;
    if (distance < kNearest || distance > kFarthest)
    {
        return;
    }
    const float x = (across * 2.0f - 1.0f) / g_inputs.projection[0][0];
    const float y = (1.0f - down * 2.0f) / g_inputs.projection[1][1];
    const float rise = g_inputs.view[2][0] * x + g_inputs.view[2][1] * y + g_inputs.view[2][2];
    g_heights.push_back(g_inputs.camera[2] + rise * distance);
}

void EndGroundSample()
{
    if (g_heights.size() < kFewestTexels)
    {
        return;
    }
    const auto low = g_heights.begin() + static_cast<ptrdiff_t>(kLowShare * static_cast<float>(g_heights.size()));
    std::nth_element(g_heights.begin(), low, g_heights.end());
    g_measured = *low;
    g_known = true;
}

float GroundLevel(float cameraHeight, float seconds)
{
    const float wanted = g_known ? g_measured : cameraHeight - kAssumedCameraHeight;
    if (!g_started || std::fabs(wanted - g_level) > kJump)
    {
        g_started = true;
        g_level = wanted;
        return g_level;
    }
    g_level += (wanted - g_level) * (1.0f - std::exp(-seconds / kSettleSeconds));
    return g_level;
}
}
