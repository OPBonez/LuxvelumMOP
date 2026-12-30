#include "input_watch.h"

#include "../log.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

namespace mop
{
namespace
{
constexpr unsigned kMostValues = 32;
constexpr unsigned kMostExamples = 40;

struct Watched
{
    const char* name = nullptr;
    float history[3] = {};
    unsigned seen = 0;
    unsigned blips = 0;
    unsigned steps = 0;
};

Watched g_values[kMostValues];
unsigned g_count = 0;
unsigned g_frames = 0;
unsigned g_examples = 0;

Watched* Find(const char* name)
{
    for (unsigned index = 0; index < g_count; ++index)
    {
        if (std::strcmp(g_values[index].name, name) == 0)
        {
            return &g_values[index];
        }
    }
    if (g_count == kMostValues)
    {
        return nullptr;
    }
    g_values[g_count].name = name;
    return &g_values[g_count++];
}
}

void WatchValue(const char* name, float value, float tolerance)
{
    Watched* watched = Find(name);
    if (!watched)
    {
        return;
    }
    watched->history[0] = watched->history[1];
    watched->history[1] = watched->history[2];
    watched->history[2] = value;
    if (++watched->seen < 3)
    {
        return;
    }
    const float before = watched->history[0];
    const float middle = watched->history[1];
    const float away = std::fabs(middle - before);
    const bool returned = std::fabs(value - before) < away * 0.5f && std::fabs(value - middle) > tolerance;
    if (away <= tolerance)
    {
        return;
    }
    ++(returned ? watched->blips : watched->steps);
    if (returned && g_examples < kMostExamples)
    {
        ++g_examples;
        VF_LOG_INFO("mop: for one frame %s was %.6f, before it %.6f and after it %.6f", name, middle, before, value);
    }
}

void FinishWatchedFrame()
{
    ++g_frames;
}

void ReportWatch()
{
    std::string line;
    for (unsigned index = 0; index < g_count; ++index)
    {
        Watched& watched = g_values[index];
        if (watched.blips + watched.steps > 0)
        {
            char one[96];
            std::snprintf(one, sizeof(one), " %s %u/%u,", watched.name, watched.blips, watched.steps);
            line += one;
        }
        watched.blips = 0;
        watched.steps = 0;
    }
    VF_LOG_INFO("mop: over %u fog frame(s), single-frame jumps and lasting steps:%s", g_frames,
                line.empty() ? " none" : line.c_str());
    g_frames = 0;
}
}
