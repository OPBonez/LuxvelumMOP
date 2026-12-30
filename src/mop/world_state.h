#pragma once

namespace mop
{
struct WorldState
{
    int mapId = -1;
    int zoneId = 0;
    int hour = 0;
    int minute = 0;
    float dayFraction = 0.0f;
};

bool ReadWorldState(WorldState& state);
}
