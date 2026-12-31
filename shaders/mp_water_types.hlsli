#ifndef MP_WATER_TYPES_HLSLI
#define MP_WATER_TYPES_HLSLI

static const int kMostWaterTypes = 24;
static const int kWaveRows = 3;
static const int kRowsPerWaterType = 4 + kWaveRows;
static const int kFoamRows = 7;
static const int kMostFoamPatterns = 16;
static const int kBelowLayers = 3;
static const float kOceanMark = 2.0;
static const float kBuildingMark = 1.0;
static const float kRoomStrength = 1.0;
static const float kMarkWidth = 0.25;

cbuffer WaterTypes : register(b12)
{
    float4 waterSun;
    float4 waterBody;
    float4 waterSky;
    float4 waterGrid;
    float4 waterKinds;
    float4 waterGlint;
    float4 waterFoamSun;
    float4 waterFoamAmbient;
    float4 waterCurrent;
    float4 waterWaveScales[kWaveRows];
    float4 waterTypes[kMostWaterTypes * kRowsPerWaterType];
    float4 waterFoam[kMostWaterTypes * kFoamRows];
    float4 waterFoamTints[kMostFoamPatterns * 2];
    float4 waterBelowOwn[kBelowLayers];
    float4 waterBelowSunlit[kBelowLayers];
    float4 waterBelowLight;
};

Texture2D<uint> TypeMap : register(t16);
SamplerState TileSampler : register(s5);

struct TypeMix
{
    int types[4];
    float weights[4];
};

struct WaterLook
{
    float3 absorption;
    float reflection;
    float4 intensities;
    float3 crest;
    float anisotropy;
    float3 trough;
    float roughness;
    float4 waves[kWaveRows];
};

struct WaterLight
{
    float3 sun;
    float3 sky;
    float3 direction;
    float visible;
    float3 glint;
    float zoneOwn;
};

bool IsOcean(float4 marks)
{
    return abs(marks.z - kOceanMark) < kMarkWidth;
}

bool IsInRoom(float4 marks)
{
    return abs(marks.z - kBuildingMark) < kMarkWidth && abs(marks.w - kRoomStrength) < kMarkWidth;
}

float EdgeSoftness(float4 marks)
{
    return IsOcean(marks) ? 0.0 : waterFoamAmbient.w;
}

float4 TypeRow(int type, int row)
{
    return waterTypes[type * kRowsPerWaterType + row];
}

float4 FoamRow(int type, int row)
{
    return waterFoam[type * kFoamRows + row];
}

int TypeOfChunk(int2 chunk)
{
    uint kept = TypeMap.Load(int3(chunk, 0));
    return kept > 0 ? (int)kept - 1 : (int)waterKinds.x;
}

TypeMix TypesAt(float3 place, float4 marks)
{
    float2 chunk = (waterGrid.x - place.yx) * waterGrid.y - 0.5;
    int2 first = (int2)floor(chunk);
    float2 share = chunk - floor(chunk);
    float weights[4] = {(1.0 - share.x) * (1.0 - share.y), share.x * (1.0 - share.y), (1.0 - share.x) * share.y,
                        share.x * share.y};
    TypeMix mix;
    mix.weights = weights;
    bool single = IsOcean(marks) || IsInRoom(marks);
    int only = IsOcean(marks) ? (int)waterKinds.y : (int)waterKinds.z;
    [unroll] for (int corner = 0; corner < 4; ++corner)
    {
        mix.types[corner] = single ? only : TypeOfChunk(first + int2(corner & 1, corner >> 1));
    }
    return mix;
}

WaterLook LookOf(TypeMix mix)
{
    float4 rows[kRowsPerWaterType] = (float4[kRowsPerWaterType])0;
    [unroll] for (int corner = 0; corner < 4; ++corner)
    {
        [unroll] for (int row = 0; row < kRowsPerWaterType; ++row)
        {
            rows[row] += TypeRow(mix.types[corner], row) * mix.weights[corner];
        }
    }
    WaterLook look;
    look.absorption = rows[0].rgb;
    look.reflection = rows[0].w;
    look.intensities = rows[1];
    look.crest = rows[2].rgb;
    look.anisotropy = rows[2].w;
    look.trough = rows[3].rgb;
    look.roughness = rows[3].w;
    [unroll] for (int wave = 0; wave < kWaveRows; ++wave)
    {
        look.waves[wave] = rows[4 + wave];
    }
    return look;
}

WaterLight LightOn(float4 marks, float3 vertexLight)
{
    bool room = IsInRoom(marks);
    WaterLight light;
    light.direction = waterBody.xyz;
    light.visible = room ? 0.0 : waterSun.w;
    light.sun = room ? 0.0 : waterSun.rgb;
    light.sky = room ? waterSky.w * saturate(vertexLight) : waterSky.rgb;
    light.glint = room ? 0.0 : waterGlint.rgb;
    light.zoneOwn = waterKinds.w;
    return light;
}

#endif
