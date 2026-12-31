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

enum class CameraLiquid
{
    None,
    Water,
    Opaque
};

struct SkyState
{
    float dayFraction = 0.0f;
    float storm = 0.0f;
    float toBody[3] = {};
    float directLight[3] = {};
    float ambientLight[3] = {};
    float skyLight[5][3] = {};
    float sunDisc[3] = {};
    float oceanWater[2][3] = {};
    float riverWater[2][3] = {};
    float glow = 0.0f;
    float indoors = 0.0f;
    bool inRoom = false;
    CameraLiquid liquid = CameraLiquid::None;
    int liquidType = 0;
    float surfaceAbove = 0.0f;
    bool night = false;
};

bool InWorld();
bool GhostEffectOn();
bool ReadWorldState(WorldState& state);
bool ReadSkyState(SkyState& sky);
bool ReadClientCamera(float position[3], float direction[3]);
bool ReadOwnCharacter(float position[3]);
}
