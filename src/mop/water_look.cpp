#include "water_look.h"

#include "water_waves.h"
#include "world_state.h"
#include "../log.h"
#include "../water_data.h"
#include "../water_regions.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace mop
{
namespace
{
constexpr UINT kConstantSlot = 12;
constexpr UINT kMapSlot = 16;
constexpr int kMostTypes = 24;
constexpr int kWaveRows = 3;
constexpr int kRowsPerType = 4 + kWaveRows;
constexpr int kSpreadChunks = 2;
constexpr float kGamma = 2.2f;
constexpr float kMoonShare = 0.35f;
constexpr float kSkyShare = 14.0f / 15.0f;
constexpr float kRoomLight = 0.25f;
constexpr float kHorizonHalfWidth = 0.1f;
constexpr float kWaterF0 = 0.02f;
constexpr float kLeastClarity = 0.01f;
constexpr float kDiscAlpha = 0.02f;
constexpr float kLeastLight = 1.0e-6f;
constexpr float kLightWeights[3] = {0.2126f, 0.7152f, 0.0722f};
constexpr int kWaveReachChunks = 24;
static_assert(kWaveRows * 4 == kWaterMaxTiles, "one share for each wave pattern");

struct TypeRows
{
    float absorption[4];
    float intensities[4];
    float crest[4];
    float trough[4];
    float waves[kWaterMaxTiles];
};

struct Constants
{
    float sun[4];
    float body[4];
    float sky[4];
    float grid[4];
    float kinds[4];
    float glint[4];
    float waveScales[kWaterMaxTiles];
    TypeRows types[kMostTypes];
};
static_assert(sizeof(TypeRows) == kRowsPerType * 4 * sizeof(float), "rows of mp_water_types.hlsli");
static_assert(sizeof(Constants) == (6 + kWaveRows + kMostTypes * kRowsPerType) * 4 * sizeof(float),
              "mp_water_types.hlsli");

WaterLookSettings g_settings;
WaterData g_data;
WaterRegions g_places;
bool g_loaded = false;
ID3D11Device* g_device = nullptr;
bool g_failed = false;
ID3D11Buffer* g_buffer = nullptr;
ID3D11Texture2D* g_map = nullptr;
ID3D11ShaderResourceView* g_mapView = nullptr;
int g_mapId = -1;
std::vector<uint8_t> g_mapTypes;
bool g_mapMade = false;
bool g_mapHasTypes = false;
bool g_filledThisFrame = false;
unsigned g_framesDrawn = 0;
unsigned g_framesWithoutSky = 0;
Constants g_constants = {};

template <typename T>
void SafeRelease(T*& object)
{
    if (object)
    {
        object->Release();
        object = nullptr;
    }
}

void Linear(const float* encoded, float* light)
{
    for (int channel = 0; channel < 3; ++channel)
    {
        light[channel] = std::pow(std::max(encoded[channel], 0.0f), kGamma);
    }
}

int TypeOf(WaterClass kind)
{
    return std::max(g_data.PresetIndexOf(ForeverLiquidOf(kind)), 0);
}

void ReleaseResources()
{
    SafeRelease(g_mapView);
    SafeRelease(g_map);
    SafeRelease(g_buffer);
    g_mapMade = false;
    g_filledThisFrame = false;
}

bool EnsureResources(ID3D11DeviceContext* context)
{
    ID3D11Device* device = nullptr;
    context->GetDevice(&device);
    device->Release();
    if (device == g_device)
    {
        return !g_failed;
    }
    ReleaseResources();
    g_device = device;
    D3D11_BUFFER_DESC shape = {};
    shape.ByteWidth = sizeof(Constants);
    shape.Usage = D3D11_USAGE_DEFAULT;
    shape.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    g_failed = FAILED(device->CreateBuffer(&shape, nullptr, &g_buffer));
    if (g_failed)
    {
        VF_LOG_ERROR("mop: the water's look could not create its constants");
    }
    return !g_failed;
}

std::vector<uint8_t> TypesOfMap(int mapId, int& placed)
{
    std::vector<uint8_t> types(static_cast<size_t>(kMapGridChunks) * kMapGridChunks);
    std::vector<int> edge;
    placed = 0;
    for (const WaterRegionChunk& chunk : g_places.ChunksOf(mapId))
    {
        const int type = g_data.PresetIndexOf(chunk.foreverLiquidId);
        if (type >= 0 && type < kMostTypes)
        {
            const int place = chunk.row * kMapGridChunks + chunk.column;
            types[place] = static_cast<uint8_t>(type + 1);
            edge.push_back(place);
            ++placed;
        }
    }
    for (int ring = 0; ring < kSpreadChunks; ++ring)
    {
        std::vector<int> next;
        for (const int place : edge)
        {
            const int column = place % kMapGridChunks;
            const int row = place / kMapGridChunks;
            for (int step = 0; step < 9; ++step)
            {
                const int besideColumn = column + step % 3 - 1;
                const int besideRow = row + step / 3 - 1;
                if (besideColumn < 0 || besideRow < 0 || besideColumn >= kMapGridChunks ||
                    besideRow >= kMapGridChunks)
                {
                    continue;
                }
                uint8_t& beside = types[besideRow * kMapGridChunks + besideColumn];
                if (beside == 0)
                {
                    beside = types[place];
                    next.push_back(besideRow * kMapGridChunks + besideColumn);
                }
            }
        }
        edge.swap(next);
    }
    return types;
}

bool EnsureMap(int mapId)
{
    if (g_mapMade && mapId == g_mapId)
    {
        return g_mapView != nullptr;
    }
    g_mapMade = true;
    g_mapId = mapId;
    SafeRelease(g_mapView);
    SafeRelease(g_map);
    int placed = 0;
    g_mapTypes = TypesOfMap(mapId, placed);
    g_mapHasTypes = placed > 0;
    D3D11_TEXTURE2D_DESC shape = {};
    shape.Width = kMapGridChunks;
    shape.Height = kMapGridChunks;
    shape.MipLevels = 1;
    shape.ArraySize = 1;
    shape.Format = DXGI_FORMAT_R8_UINT;
    shape.SampleDesc.Count = 1;
    shape.Usage = D3D11_USAGE_IMMUTABLE;
    shape.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA texels = {};
    texels.pSysMem = g_mapTypes.data();
    texels.SysMemPitch = kMapGridChunks;
    if (FAILED(g_device->CreateTexture2D(&shape, &texels, &g_map)) ||
        FAILED(g_device->CreateShaderResourceView(g_map, nullptr, &g_mapView)))
    {
        SafeRelease(g_map);
        VF_LOG_ERROR("mop: the map of water types could not be made for map %d", mapId);
        return false;
    }
    VF_LOG_INFO("mop: water types of map %d, %d chunk(s) with their own%s", mapId, placed,
                g_mapHasTypes ? "" : ", so the zones' colours are used");
    return true;
}

uint32_t WavesOf(int type)
{
    uint32_t patterns = 0;
    if (type >= 0 && type < static_cast<int>(g_data.Presets().size()))
    {
        for (const int32_t pattern : g_data.Presets()[type].tiles)
        {
            if (pattern >= 0 && pattern < static_cast<int32_t>(g_data.Tiles().size()))
            {
                patterns |= 1u << pattern;
            }
        }
    }
    return patterns;
}

uint32_t WavesAround(const float* camera)
{
    uint32_t patterns = WavesOf(TypeOf(WaterClass::Lake)) | WavesOf(TypeOf(WaterClass::Ocean)) |
                        WavesOf(TypeOf(WaterClass::Interior));
    const int column = static_cast<int>((kMapGridOriginYards - camera[1]) / kMapChunkYards);
    const int row = static_cast<int>((kMapGridOriginYards - camera[0]) / kMapChunkYards);
    const int lastRow = std::min(row + kWaveReachChunks, kMapGridChunks - 1);
    const int lastColumn = std::min(column + kWaveReachChunks, kMapGridChunks - 1);
    for (int y = std::max(row - kWaveReachChunks, 0); y <= lastRow; ++y)
    {
        for (int x = std::max(column - kWaveReachChunks, 0); x <= lastColumn; ++x)
        {
            const int type = g_mapTypes[static_cast<size_t>(y) * kMapGridChunks + x];
            patterns |= type > 0 ? WavesOf(type - 1) : 0u;
        }
    }
    return patterns;
}

void FillTypes(const SkyState& sky, uint32_t waves)
{
    for (size_t pattern = 0; pattern < g_data.Tiles().size() && pattern < kWaterMaxTiles; ++pattern)
    {
        g_constants.waveScales[pattern] = 1.0f / std::max(g_data.Tiles()[pattern].size, 1.0f);
    }
    const float share = std::clamp(g_settings.zoneColours, 0.0f, 1.0f);
    const int ocean = TypeOf(WaterClass::Ocean);
    const std::vector<WaterPreset>& presets = g_data.Presets();
    const int count = std::min(static_cast<int>(presets.size()), kMostTypes);
    float zone[2][2][3];
    for (int shade = 0; shade < 2; ++shade)
    {
        Linear(sky.riverWater[shade], zone[0][shade]);
        Linear(sky.oceanWater[shade], zone[1][shade]);
    }
    for (int type = 0; type < count; ++type)
    {
        const WaterPreset& preset = presets[type];
        TypeRows& rows = g_constants.types[type];
        const float density = preset.absorption[3] / std::max(g_settings.clarity, kLeastClarity);
        const auto& tint = zone[type == ocean ? 1 : 0];
        for (int channel = 0; channel < 3; ++channel)
        {
            rows.absorption[channel] = preset.absorption[channel] * density;
            rows.crest[channel] =
                preset.scatteringTop[channel] + (tint[0][channel] - preset.scatteringTop[channel]) * share;
            rows.trough[channel] =
                preset.scatteringBottom[channel] + (tint[1][channel] - preset.scatteringBottom[channel]) * share;
        }
        rows.absorption[3] = preset.roughness[2] * g_settings.reflections;
        std::memcpy(rows.intensities, preset.scatteringIntensities, sizeof(rows.intensities));
        rows.crest[3] = preset.scatteringBottom[3];
        rows.trough[3] = preset.roughness[1];
        const uint32_t own = WavesOf(type) & waves;
        for (int pattern = 0; pattern < kWaterMaxTiles; ++pattern)
        {
            rows.waves[pattern] = own & (1u << pattern) ? 1.0f : 0.0f;
        }
    }
}

float Brightness(const float* light)
{
    return kLightWeights[0] * light[0] + kLightWeights[1] * light[1] + kLightWeights[2] * light[2];
}

void FillGlint(const SkyState& sky, const float* direct, float visible)
{
    float disc[3];
    Linear(sky.night ? sky.directLight : sky.sunDisc, disc);
    const float discLight = Brightness(disc);
    const float strength = visible * (1.0f - sky.storm) * g_settings.glint *
                           (sky.night ? g_settings.moonGlint * kMoonShare : 1.0f);
    const float scale = discLight > kLeastLight ? strength * Brightness(direct) / discLight : 0.0f;
    for (int channel = 0; channel < 3; ++channel)
    {
        g_constants.glint[channel] = disc[channel] * scale;
    }
    g_constants.glint[3] = kDiscAlpha * g_settings.glintWidth;
}

void FillLight(const SkyState& sky)
{
    const float height = std::clamp((sky.toBody[2] + kHorizonHalfWidth) / (2.0f * kHorizonHalfWidth), 0.0f, 1.0f);
    const float visible = height * height * (3.0f - 2.0f * height);
    const float grazing = std::pow(1.0f - std::clamp(sky.toBody[2], 0.0f, 1.0f), 5.0f);
    const float enters = 1.0f - (kWaterF0 + (1.0f - kWaterF0) * grazing);
    float sun[3];
    Linear(sky.directLight, sun);
    float around[3] = {};
    for (const auto& band : sky.skyLight)
    {
        float light[3];
        Linear(band, light);
        for (int channel = 0; channel < 3; ++channel)
        {
            around[channel] += light[channel] / static_cast<float>(std::size(sky.skyLight));
        }
    }
    for (int channel = 0; channel < 3; ++channel)
    {
        g_constants.sun[channel] = sun[channel] * (sky.night ? kMoonShare : 1.0f) * visible * enters;
        g_constants.body[channel] = sky.toBody[channel];
        g_constants.sky[channel] = around[channel] * kSkyShare;
    }
    g_constants.sun[3] = visible;
    g_constants.body[3] = g_settings.waviness;
    g_constants.sky[3] = kRoomLight;
    FillGlint(sky, sun, visible);
}

bool FillFrame(ID3D11DeviceContext* context)
{
    if (g_filledThisFrame)
    {
        return true;
    }
    WorldState world;
    SkyState sky;
    float camera[3] = {};
    float direction[3] = {};
    if (!ReadWorldState(world) || !ReadSkyState(sky) || !ReadClientCamera(camera, direction) ||
        !EnsureMap(world.mapId))
    {
        ++g_framesWithoutSky;
        return false;
    }
    const uint32_t waves = WavesAround(camera);
    FillTypes(sky, SimulateWaterWaves(context, waves) ? waves : 0u);
    FillLight(sky);
    g_constants.grid[0] = kMapGridOriginYards;
    g_constants.grid[1] = 1.0f / kMapChunkYards;
    g_constants.kinds[0] = static_cast<float>(TypeOf(WaterClass::Lake));
    g_constants.kinds[1] = static_cast<float>(TypeOf(WaterClass::Ocean));
    g_constants.kinds[2] = static_cast<float>(TypeOf(WaterClass::Interior));
    g_constants.kinds[3] = g_mapHasTypes ? 0.0f : 1.0f;
    context->UpdateSubresource(g_buffer, 0, nullptr, &g_constants, 0, 0);
    g_filledThisFrame = true;
    ++g_framesDrawn;
    return true;
}
}

void ConfigureWaterLook(const WaterLookSettings& settings, const std::string& typesPath,
                        const std::string& placesPath)
{
    g_settings = settings;
    g_loaded = settings.enabled && g_data.Load(typesPath) && !g_data.Presets().empty();
    if (g_loaded)
    {
        g_places.Load(placesPath);
        ConfigureWaterWaves({settings.waves, settings.wind}, g_data.Tiles());
    }
    VF_LOG_INFO("mop: the water's own colours %s, %d type(s), clearness %.2f, zone colours %.2f",
                g_loaded ? "on" : "off", static_cast<int>(g_data.Presets().size()), settings.clarity,
                settings.zoneColours);
}

bool WaterLookReady(ID3D11DeviceContext* context)
{
    return g_loaded && EnsureResources(context) && FillFrame(context);
}

void BindWaterLook(ID3D11DeviceContext* context)
{
    context->PSSetConstantBuffers(kConstantSlot, 1, &g_buffer);
    context->PSSetShaderResources(kMapSlot, 1, &g_mapView);
    BindWaterWaves(context);
}

void FinishWaterLookFrame()
{
    g_filledThisFrame = false;
}

void ReportWaterLook()
{
    WorldState world;
    float camera[3] = {};
    float direction[3] = {};
    if (!g_loaded || !ReadWorldState(world) || !ReadClientCamera(camera, direction))
    {
        return;
    }
    const Constants& c = g_constants;
    VF_LOG_INFO("mop:   our water in %u frame(s), without a sky in %u; type here %u; sun %.3f %.3f %.3f at height "
                "%.2f, sky %.3f %.3f %.3f, glint %.3f %.3f %.3f",
                g_framesDrawn, g_framesWithoutSky, g_places.LiquidAt(world.mapId, camera), c.sun[0], c.sun[1], c.sun[2],
                c.body[2], c.sky[0], c.sky[1], c.sky[2], c.glint[0], c.glint[1], c.glint[2]);
    ReportWaterWaves();
    g_framesDrawn = 0;
    g_framesWithoutSky = 0;
}
}
