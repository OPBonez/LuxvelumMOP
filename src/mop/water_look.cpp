#include "water_look.h"

#include "depth_selection.h"
#include "water_current.h"
#include "water_foam.h"
#include "water_waves.h"
#include "world_fog_pass.h"
#include "world_state.h"
#include "zone_fog.h"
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
constexpr int kFoamRows = 7;
constexpr int kMostFoamPatterns = 16;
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
constexpr float kMostSoftness = 4.0f;
constexpr double kFoamDrift[2] = {0.8, 0.6};
static_assert(kWaveRows * 4 == kWaterMaxTiles, "one share for each wave pattern");

struct TypeRows
{
    float absorption[4];
    float intensities[4];
    float crest[4];
    float trough[4];
    float waves[kWaterMaxTiles];
};

struct FoamRows
{
    float shore[4];
    float deep[4];
    float wave[4];
    float patterns[4];
    float drift[4];
    float deepDrift[4];
    float rapids[4];
};

struct FoamTints
{
    float low[4];
    float high[4];
};

struct Constants
{
    float sun[4];
    float body[4];
    float sky[4];
    float grid[4];
    float kinds[4];
    float glint[4];
    float foamSun[4];
    float foamAmbient[4];
    float current[4];
    float waveScales[kWaterMaxTiles];
    TypeRows types[kMostTypes];
    FoamRows foam[kMostTypes];
    FoamTints foamTints[kMostFoamPatterns];
    WaterGlow below;
};
static_assert(sizeof(TypeRows) == kRowsPerType * 4 * sizeof(float), "rows of mp_water_types.hlsli");
static_assert(sizeof(FoamRows) == kFoamRows * 4 * sizeof(float), "foam rows of mp_water_types.hlsli");
static_assert(sizeof(Constants) == (9 + kWaveRows + kMostTypes * (kRowsPerType + kFoamRows) + 2 * kMostFoamPatterns +
                                        2 * kMostZoneLayers + 1) *
                                       4 * sizeof(float),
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
bool g_filledThisFrame = false;
unsigned g_framesDrawn = 0;
unsigned g_framesWithoutSky = 0;
bool g_glowKnown = false;
unsigned g_framesBelow = 0;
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
    VF_LOG_INFO("mop: water types of map %d, %d chunk(s) with their own", mapId, placed);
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

void FillTypes(uint32_t waves)
{
    for (size_t pattern = 0; pattern < g_data.Tiles().size() && pattern < kWaterMaxTiles; ++pattern)
    {
        g_constants.waveScales[pattern] = 1.0f / std::max(g_data.Tiles()[pattern].size, 1.0f);
    }
    const std::vector<WaterPreset>& presets = g_data.Presets();
    const int count = std::min(static_cast<int>(presets.size()), kMostTypes);
    for (int type = 0; type < count; ++type)
    {
        const WaterPreset& preset = presets[type];
        TypeRows& rows = g_constants.types[type];
        const float density = preset.absorption[3] / std::max(g_settings.clarity, kLeastClarity);
        for (int channel = 0; channel < 3; ++channel)
        {
            rows.absorption[channel] = preset.absorption[channel] * density;
            rows.crest[channel] = preset.scatteringTop[channel];
            rows.trough[channel] = preset.scatteringBottom[channel];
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

double Seconds()
{
    LARGE_INTEGER frequency;
    LARGE_INTEGER now;
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&now);
    return static_cast<double>(now.QuadPart) / static_cast<double>(frequency.QuadPart);
}

void Drift(double seconds, float speed, float* offset)
{
    for (int axis = 0; axis < 2; ++axis)
    {
        const double travelled = seconds * kFoamDrift[axis] * speed;
        offset[axis] = static_cast<float>(travelled - std::floor(travelled));
    }
}

float FoamPattern(const WaterPreset& preset, WaterMaskSlot slot)
{
    const int32_t pattern = preset.masks[static_cast<int>(slot)];
    return pattern >= 0 && pattern < kMostFoamPatterns ? static_cast<float>(pattern) : -1.0f;
}

void FillFoamTints()
{
    const std::vector<WaterMaskLevels>& masks = g_data.Masks();
    const int count = std::min(static_cast<int>(masks.size()), kMostFoamPatterns);
    for (int pattern = 0; pattern < count; ++pattern)
    {
        FoamTints& tints = g_constants.foamTints[pattern];
        for (int channel = 0; channel < 3; ++channel)
        {
            tints.low[channel] = std::clamp(masks[pattern].info.tintLow[channel], 0.0f, 1.0f);
            tints.high[channel] = std::clamp(masks[pattern].info.tintHigh[channel], 0.0f, 1.0f);
        }
        tints.high[3] = static_cast<float>(ColouredFoamSlice(pattern));
    }
}

void FillFoam(bool ready, const SkyState& sky)
{
    const double seconds = Seconds();
    const int ocean = TypeOf(WaterClass::Ocean);
    const std::vector<WaterPreset>& presets = g_data.Presets();
    const int count = std::min(static_cast<int>(presets.size()), kMostTypes);
    for (int type = 0; type < count; ++type)
    {
        const WaterPreset& preset = presets[type];
        FoamRows& rows = g_constants.foam[type];
        const float wanted = type == ocean ? g_settings.seaFoam : g_settings.riverFoam;
        const float strength = ready ? std::max(wanted, 0.0f) : 0.0f;
        std::memcpy(rows.shore, preset.shoreFoam, sizeof(rows.shore));
        std::memcpy(rows.deep, preset.depthFadeFoam, sizeof(rows.deep));
        std::memcpy(rows.wave, preset.waveFoamScaling, sizeof(rows.wave));
        rows.shore[0] = std::max(preset.shoreFoam[0], 0.0f) * strength;
        rows.shore[3] = FoamPattern(preset, WaterMaskSlot::ShoreFoam);
        rows.deep[0] = std::max(preset.depthFadeFoam[0], 0.0f) * strength;
        rows.deep[3] = FoamPattern(preset, WaterMaskSlot::DepthFoam);
        rows.wave[3] = std::max(preset.waveFoam[0], 0.0f) * strength;
        rows.patterns[0] = FoamPattern(preset, WaterMaskSlot::HighFoam);
        rows.patterns[1] = FoamPattern(preset, WaterMaskSlot::MidFoam);
        rows.patterns[2] = FoamPattern(preset, WaterMaskSlot::LowFoam);
        rows.patterns[3] = FoamPattern(preset, WaterMaskSlot::RiverFoam);
        rows.rapids[0] = std::max(preset.flow[0], 0.0f) * strength;
        rows.rapids[1] = preset.flow[1];
        Drift(seconds, preset.flow[2], rows.rapids + 2);
        Drift(seconds, preset.waveFoam[1], rows.drift);
        Drift(seconds, preset.shoreFoam[3], rows.drift + 2);
        Drift(seconds, preset.depthFadeFoam[3], rows.deepDrift);
    }
    std::memcpy(g_constants.foamSun, sky.directLight, sizeof(sky.directLight));
    std::memcpy(g_constants.foamAmbient, sky.ambientLight, sizeof(sky.ambientLight));
    g_constants.foamAmbient[3] = std::clamp(g_settings.shoreSoftness, 0.0f, kMostSoftness);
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

void FillGlow(SkyState sky, const float* camera, const float* direction)
{
    sky.storm = StormShownAsTest() ? 1.0f : sky.storm;
    g_glowKnown = ZoneFogShown() && ResolveWaterGlow(sky, camera, direction, GlowStepFollows(), g_constants.below);
    g_framesBelow += g_glowKnown ? 1 : 0;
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
    FillTypes(SimulateWaterWaves(context, waves) ? waves : 0u);
    FillLight(sky);
    FillGlow(sky, camera, direction);
    FillFoam(WaterFoamReady(context), sky);
    FillWaterCurrent(context, world.mapId, camera, g_constants.current);
    g_constants.grid[0] = kMapGridOriginYards;
    g_constants.grid[1] = 1.0f / kMapChunkYards;
    g_constants.kinds[0] = static_cast<float>(TypeOf(WaterClass::Lake));
    g_constants.kinds[1] = static_cast<float>(TypeOf(WaterClass::Ocean));
    g_constants.kinds[2] = static_cast<float>(TypeOf(WaterClass::Interior));
    g_constants.kinds[3] = std::clamp(g_settings.zoneColours, 0.0f, 1.0f);
    context->UpdateSubresource(g_buffer, 0, nullptr, &g_constants, 0, 0);
    g_filledThisFrame = true;
    ++g_framesDrawn;
    return true;
}
}

void ConfigureWaterLook(const WaterLookSettings& settings, const std::string& typesPath,
                        const std::string& placesPath, const std::string& currentPath)
{
    g_settings = settings;
    g_loaded = settings.enabled && g_data.Load(typesPath) && !g_data.Presets().empty();
    if (g_loaded)
    {
        g_places.Load(placesPath);
        ConfigureWaterWaves({settings.waves, settings.wind}, g_data.Tiles());
        ConfigureWaterFoam(g_data.Masks());
        ConfigureWaterCurrent(settings.current, currentPath);
        FillFoamTints();
    }
    VF_LOG_INFO("mop: the water's own colours %s, %d type(s), clearness %.2f, zone colours %.2f, "
                "foam %.2f at sea and %.2f on lakes and rivers, whose edge is softened by %.2f",
                g_loaded ? "on" : "off", static_cast<int>(g_data.Presets().size()), settings.clarity,
                settings.zoneColours, settings.seaFoam, settings.riverFoam, settings.shoreSoftness);
}

void UpdateWaterLook(const WaterLookSettings& settings)
{
    const bool enabled = g_settings.enabled;
    g_settings = settings;
    g_settings.enabled = enabled;
    UpdateWaterWaves({settings.waves, settings.wind});
    UpdateWaterCurrent(settings.current);
}

bool WaterLookReady(ID3D11DeviceContext* context)
{
    return g_loaded && EnsureResources(context) && FillFrame(context);
}

bool WaterGlowKnown()
{
    return g_filledThisFrame && g_glowKnown;
}

void BindWaterLook(ID3D11DeviceContext* context)
{
    context->PSSetConstantBuffers(kConstantSlot, 1, &g_buffer);
    context->PSSetShaderResources(kMapSlot, 1, &g_mapView);
    BindWaterWaves(context);
    BindWaterFoam(context);
    BindWaterCurrent(context);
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
    if (g_framesBelow > 0)
    {
        float own[3] = {};
        float sunlit[3] = {};
        for (int layer = 0; layer < kMostZoneLayers; ++layer)
        {
            for (int channel = 0; channel < 3; ++channel)
            {
                own[channel] += c.below.own[layer][channel];
                sunlit[channel] += c.below.sunlit[layer][channel];
            }
        }
        VF_LOG_INFO("mop:   the surface from below in %u frame(s), the water's own light %.3f %.3f %.3f and sunlit "
                    "%.3f %.3f %.3f, light %.2f %.2f %.2f",
                    g_framesBelow, own[0], own[1], own[2], sunlit[0], sunlit[1], sunlit[2], c.below.light[0],
                    c.below.light[1], c.below.light[2]);
    }
    g_framesBelow = 0;
    ReportWaterWaves();
    ReportWaterCurrent(camera);
    g_framesDrawn = 0;
    g_framesWithoutSky = 0;
}
}
