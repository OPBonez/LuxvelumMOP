#ifndef MP_WATER_CURRENT_HLSLI
#define MP_WATER_CURRENT_HLSLI

#include "mp_water_types.hlsli"

Texture2D<float2> CurrentMap : register(t21);

static const float kTileOrigin = 17066.666;
static const float kTilesPerYard = 0.001875;
static const float kCurrentTexels = 256.0;
static const float kCurrentTiles = 3.0;
static const float kCurrentDecode = 1.9921875;
static const float kCurrentSpeed = 0.70710677;
static const float kCurrentTravelYards = 50.0;
static const float kCurrentReachYards = 533.0;
static const float kCurrentFadeYards = 133.0;
static const float kSlowestCurrent = 0.001;

struct Current
{
    float2 first;
    float2 second;
    float secondShare;
    float speed;
};

Current CurrentAt(float2 place, float2 fromCamera, float4 marks)
{
    Current current;
    current.first = place;
    current.second = place;
    current.secondShare = 0.0;
    current.speed = 0.0;
    float2 away = abs(fromCamera);
    float strength = waterCurrent.z * saturate((kCurrentReachYards - max(away.x, away.y)) / kCurrentFadeYards);
    [branch] if (strength > 0.0 && !IsInRoom(marks))
    {
        float2 tiles = (kTileOrigin - place.yx) * kTilesPerYard;
        float2 tile = floor(tiles);
        float2 texel = (tile - waterCurrent.xy) * kCurrentTexels + 0.5 + (tiles - tile) * (kCurrentTexels - 1.0);
        float2 kept = CurrentMap.SampleLevel(TileSampler, texel / (kCurrentTexels * kCurrentTiles), 0.0);
        float2 flow = (kept * kCurrentDecode - 1.0) * strength;
        float speed = length(flow) * kCurrentSpeed;
        float2 travel = float2(flow.y, -flow.x) * kCurrentTravelYards;
        current.speed = speed > kSlowestCurrent ? speed : 0.0;
        current.first += travel * waterCurrent.w;
        current.second += travel * frac(waterCurrent.w + 0.5);
        current.secondShare = 2.0 * abs(waterCurrent.w - 0.5);
    }
    return current;
}

#endif
