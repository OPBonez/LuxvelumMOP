#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace mop
{
constexpr uint32_t kLampIndoors = 1;

struct PlacedLamp
{
    float position[3];
    float colour[3];
    uint32_t flags;
};

static_assert(sizeof(PlacedLamp) == 28, "a lamp of lampdata.bin");

struct PlacedLamps
{
    const PlacedLamp* first = nullptr;
    size_t count = 0;
};

bool LoadLampData(const std::string& path);
PlacedLamps LampsOfMap(int mapId);
}
