#include "water_waves.h"

#include "pass_timer.h"
#include "../log.h"
#include "../water_spectrum.h"

#include "shaders/mp_water_waves_columns.h"
#include "shaders/mp_water_waves_maps.h"
#include "shaders/mp_water_waves_rows.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <iterator>

namespace mop
{
namespace
{
constexpr int kSide = kWaterFftHighResolution;
constexpr int kStages = 8;
constexpr UINT kTexels = kSide * kSide;
constexpr UINT kMapGroups = kSide / 8;
constexpr UINT kFirstMapSlot = 17;
constexpr float kLongestStepSeconds = 0.1f;
constexpr float kWindDirection[2] = {0.8f, 0.6f};
static_assert(1 << kStages == kSide, "kStages of mp_water_waves.hlsl");

struct Mode
{
    float values[4];
};

struct PassConstants
{
    float spectrum[4];
    float stencil[4];
    float foam[4];
    float oxygen[4];
    UINT tile[4];
};
static_assert(sizeof(PassConstants) == 80, "WavePass of mp_water_waves.hlsl");

struct Buffer
{
    ID3D11Buffer* object = nullptr;
    ID3D11ShaderResourceView* read = nullptr;
    ID3D11UnorderedAccessView* write = nullptr;
};

struct Maps
{
    ID3D11Texture2D* object = nullptr;
    ID3D11ShaderResourceView* read = nullptr;
    ID3D11UnorderedAccessView* write = nullptr;
};

struct Resources
{
    ID3D11ComputeShader* rows = nullptr;
    ID3D11ComputeShader* columns = nullptr;
    ID3D11ComputeShader* maps = nullptr;
    ID3D11Buffer* constants = nullptr;
    Buffer modes;
    Buffer grid;
    Buffer foamState;
    Maps surface;
    Maps foam;
    ID3D11ShaderResourceView* levels[kWaterMaxTiles] = {};
};

enum class Making
{
    Nothing,
    Working,
    Ready
};

WaterWaveSettings g_settings;
WaterWaveSettings g_madeFor = {0.0f, 0.0f};
std::vector<WaterFftTile> g_tiles;
std::vector<Mode> g_modes;
std::vector<Mode> g_nextModes;
std::atomic<Making> g_making = Making::Nothing;
bool g_prepared = false;
ID3D11Device* g_device = nullptr;
bool g_failed = false;
Resources g_resources;
PassTimer g_timer;
double g_lastSeconds = -1.0;
uint32_t g_lastTiles = 0;
unsigned g_frames = 0;

template <typename T>
void SafeRelease(T*& object)
{
    if (object)
    {
        object->Release();
        object = nullptr;
    }
}

template <typename Views>
void ReleaseViews(Views& views)
{
    SafeRelease(views.write);
    SafeRelease(views.read);
    SafeRelease(views.object);
}

void ReleaseResources()
{
    for (ID3D11ShaderResourceView*& level : g_resources.levels)
    {
        SafeRelease(level);
    }
    ReleaseViews(g_resources.foam);
    ReleaseViews(g_resources.surface);
    ReleaseViews(g_resources.foamState);
    ReleaseViews(g_resources.grid);
    ReleaseViews(g_resources.modes);
    SafeRelease(g_resources.constants);
    SafeRelease(g_resources.maps);
    SafeRelease(g_resources.columns);
    SafeRelease(g_resources.rows);
    g_timer.Release();
}

double Seconds()
{
    LARGE_INTEGER frequency;
    LARGE_INTEGER now;
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&now);
    return static_cast<double>(now.QuadPart) / static_cast<double>(frequency.QuadPart);
}

bool MakeBuffer(ID3D11Device* device, UINT count, UINT stride, bool written, const void* contents, Buffer& buffer)
{
    D3D11_BUFFER_DESC shape = {};
    shape.ByteWidth = count * stride;
    shape.Usage = contents && !written ? D3D11_USAGE_IMMUTABLE : D3D11_USAGE_DEFAULT;
    shape.BindFlags = D3D11_BIND_SHADER_RESOURCE | (written ? D3D11_BIND_UNORDERED_ACCESS : 0u);
    shape.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    shape.StructureByteStride = stride;
    D3D11_SUBRESOURCE_DATA data = {};
    data.pSysMem = contents;
    return SUCCEEDED(device->CreateBuffer(&shape, contents ? &data : nullptr, &buffer.object)) &&
           SUCCEEDED(device->CreateShaderResourceView(buffer.object, nullptr, &buffer.read)) &&
           (!written || SUCCEEDED(device->CreateUnorderedAccessView(buffer.object, nullptr, &buffer.write)));
}

bool MakeMaps(ID3D11Device* device, DXGI_FORMAT format, UINT levels, Maps& maps)
{
    const UINT slices = static_cast<UINT>(g_tiles.size());
    D3D11_TEXTURE2D_DESC shape = {};
    shape.Width = kSide;
    shape.Height = kSide;
    shape.MipLevels = levels;
    shape.ArraySize = slices;
    shape.Format = format;
    shape.SampleDesc.Count = 1;
    shape.Usage = D3D11_USAGE_DEFAULT;
    shape.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    if (levels > 1)
    {
        shape.BindFlags |= D3D11_BIND_RENDER_TARGET;
        shape.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
    }
    D3D11_SHADER_RESOURCE_VIEW_DESC read = {};
    read.Format = format;
    read.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
    read.Texture2DArray.MipLevels = levels;
    read.Texture2DArray.ArraySize = slices;
    D3D11_UNORDERED_ACCESS_VIEW_DESC write = {};
    write.Format = format;
    write.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2DARRAY;
    write.Texture2DArray.ArraySize = slices;
    return SUCCEEDED(device->CreateTexture2D(&shape, nullptr, &maps.object)) &&
           SUCCEEDED(device->CreateShaderResourceView(maps.object, &read, &maps.read)) &&
           SUCCEEDED(device->CreateUnorderedAccessView(maps.object, &write, &maps.write));
}

bool MakeLevelViews(ID3D11Device* device)
{
    for (size_t tile = 0; tile < g_tiles.size(); ++tile)
    {
        D3D11_SHADER_RESOURCE_VIEW_DESC shape = {};
        g_resources.surface.read->GetDesc(&shape);
        shape.Texture2DArray.FirstArraySlice = static_cast<UINT>(tile);
        shape.Texture2DArray.ArraySize = 1;
        if (FAILED(device->CreateShaderResourceView(g_resources.surface.object, &shape, &g_resources.levels[tile])))
        {
            return false;
        }
    }
    return true;
}

bool MakeResources(ID3D11Device* device)
{
    Resources& made = g_resources;
    D3D11_BUFFER_DESC constants = {};
    constants.ByteWidth = sizeof(PassConstants);
    constants.Usage = D3D11_USAGE_DEFAULT;
    constants.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    const UINT texels = kTexels * static_cast<UINT>(g_tiles.size());
    return SUCCEEDED(device->CreateComputeShader(g_mp_water_waves_rows, sizeof(g_mp_water_waves_rows), nullptr,
                                                 &made.rows)) &&
           SUCCEEDED(device->CreateComputeShader(g_mp_water_waves_columns, sizeof(g_mp_water_waves_columns), nullptr,
                                                 &made.columns)) &&
           SUCCEEDED(device->CreateComputeShader(g_mp_water_waves_maps, sizeof(g_mp_water_waves_maps), nullptr,
                                                 &made.maps)) &&
           SUCCEEDED(device->CreateBuffer(&constants, nullptr, &made.constants)) &&
           MakeBuffer(device, texels, sizeof(Mode), false, g_modes.data(), made.modes) &&
           MakeBuffer(device, kTexels, 4 * sizeof(float), true, nullptr, made.grid) &&
           MakeBuffer(device, texels, 2 * sizeof(float), true, nullptr, made.foamState) &&
           MakeMaps(device, DXGI_FORMAT_R16G16B16A16_FLOAT, kStages + 1, made.surface) &&
           MakeMaps(device, DXGI_FORMAT_R16G16_FLOAT, 1, made.foam) && MakeLevelViews(device);
}

void ClearMaps(ID3D11DeviceContext* context)
{
    const float still[4] = {};
    const UINT none[4] = {};
    context->ClearUnorderedAccessViewUint(g_resources.foamState.write, none);
    context->ClearUnorderedAccessViewFloat(g_resources.surface.write, still);
    context->ClearUnorderedAccessViewFloat(g_resources.foam.write, still);
    context->GenerateMips(g_resources.surface.read);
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
    g_failed = !MakeResources(device);
    if (g_failed)
    {
        ReleaseResources();
        VF_LOG_ERROR("mop: the water's waves could not be made, the water stays flat");
        return false;
    }
    ClearMaps(context);
    VF_LOG_INFO("mop: the water's waves ready, %d pattern(s) of %d by %d", static_cast<int>(g_tiles.size()), kSide,
                kSide);
    return true;
}

PassConstants ConstantsFor(size_t index, const WaterLoopClock& clock, float step)
{
    const WaterFftTile& tile = g_tiles[index];
    const double length = WaterTileLength(tile);
    const WaterSurfaceStencil stencil = MakeWaterSurfaceStencil(kSide, length);
    PassConstants constants = {};
    constants.spectrum[0] = static_cast<float>(kWaterTwoPi / length);
    constants.spectrum[1] = WaterLoopFrequenciesPerRootRadius(length);
    constants.spectrum[2] = clock.coarse;
    constants.spectrum[3] = clock.fine;
    constants.stencil[0] = static_cast<float>(stencil.halfTexelsPerUnit);
    constants.stencil[1] = static_cast<float>(stencil.wideRadius);
    constants.stencil[2] = static_cast<float>(stencil.inverseWideBaseline);
    constants.stencil[3] = step;
    std::copy(std::begin(tile.foam), std::end(tile.foam), constants.foam);
    constants.foam[3] = 1.0f / static_cast<float>(kTexels);
    std::copy(std::begin(tile.oxygen), std::end(tile.oxygen), constants.oxygen);
    constants.tile[0] = static_cast<UINT>(index);
    constants.tile[1] = static_cast<UINT>(index) * kTexels;
    return constants;
}

void ClearBindings(ID3D11DeviceContext* context)
{
    ID3D11ShaderResourceView* const nothingRead = nullptr;
    ID3D11UnorderedAccessView* const nothingWritten[3] = {};
    context->CSSetShaderResources(0, 1, &nothingRead);
    context->CSSetUnorderedAccessViews(0, 3, nothingWritten, nullptr);
}

DWORD WINAPI MakeModes(LPVOID)
{
    const std::vector<float> noise = WaterSpectrumNoise(kSide);
    g_nextModes.resize(g_tiles.size() * kTexels);
    Mode* mode = g_nextModes.data();
    for (const WaterFftTile& tile : g_tiles)
    {
        WaterSpectrumShape shape = MakeWaterSpectrumShape(tile, g_madeFor.wind, kWindDirection);
        shape.amplitude *= static_cast<double>(g_madeFor.height) * g_madeFor.height;
        for (const WaterForeverAmplitude& amplitude : WaterReferenceH0(noise, kSide, shape))
        {
            *mode++ = {{static_cast<float>(amplitude.towards.real()), static_cast<float>(amplitude.towards.imag()),
                        static_cast<float>(amplitude.awayReal), amplitude.rootRadius}};
        }
    }
    g_making = Making::Ready;
    return 0;
}

void MakeWantedModes()
{
    g_madeFor = g_settings;
    g_making = Making::Working;
    HANDLE thread = CreateThread(nullptr, 0, &MakeModes, nullptr, 0, nullptr);
    if (thread)
    {
        CloseHandle(thread);
        return;
    }
    g_making = Making::Nothing;
}

void TakeModes()
{
    g_modes.swap(g_nextModes);
    g_prepared = true;
    g_making = Making::Nothing;
    if (!g_device || g_failed)
    {
        return;
    }
    Buffer modes;
    if (MakeBuffer(g_device, static_cast<UINT>(g_modes.size()), sizeof(Mode), false, g_modes.data(), modes))
    {
        ReleaseViews(g_resources.modes);
        g_resources.modes = modes;
        return;
    }
    ReleaseViews(modes);
}

void FollowSettings()
{
    if (g_making == Making::Ready)
    {
        TakeModes();
    }
    if (g_making == Making::Nothing && !(g_madeFor == g_settings))
    {
        MakeWantedModes();
    }
}

bool WavesWanted()
{
    return !g_tiles.empty() && g_tiles.size() <= kWaterMaxTiles && g_settings.height > 0.0f;
}

void SimulateTile(ID3D11DeviceContext* context, size_t index, const WaterLoopClock& clock, float step)
{
    const Resources& made = g_resources;
    const PassConstants constants = ConstantsFor(index, clock, step);
    context->UpdateSubresource(made.constants, 0, nullptr, &constants, 0, 0);

    context->CSSetUnorderedAccessViews(0, 1, &made.grid.write, nullptr);
    context->CSSetShaderResources(0, 1, &made.modes.read);
    context->CSSetShader(made.rows, nullptr, 0);
    context->Dispatch(kSide, 1, 1);
    context->CSSetShader(made.columns, nullptr, 0);
    context->Dispatch(kSide, 1, 1);

    ID3D11UnorderedAccessView* const written[3] = {made.foamState.write, made.surface.write, made.foam.write};
    context->CSSetUnorderedAccessViews(0, 3, written, nullptr);
    context->CSSetShaderResources(0, 1, &made.grid.read);
    context->CSSetShader(made.maps, nullptr, 0);
    context->Dispatch(kMapGroups, kMapGroups, 1);
    ClearBindings(context);
}
}

void ConfigureWaterWaves(const WaterWaveSettings& settings, const std::vector<WaterFftTile>& tiles)
{
    g_settings = settings;
    g_tiles = tiles;
    if (WavesWanted())
    {
        g_madeFor = g_settings;
        g_making = Making::Working;
    }
}

void UpdateWaterWaves(const WaterWaveSettings& settings)
{
    g_settings = settings;
}

void PrepareWaterWaves()
{
    if (g_making == Making::Working)
    {
        MakeModes(nullptr);
    }
}

bool SimulateWaterWaves(ID3D11DeviceContext* context, uint32_t tiles)
{
    if (!WavesWanted())
    {
        return false;
    }
    FollowSettings();
    if (!g_prepared || !EnsureResources(context))
    {
        return false;
    }
    const double seconds = Seconds();
    const double passed = g_lastSeconds < 0.0 ? 0.0 : seconds - g_lastSeconds;
    const float step = std::clamp(static_cast<float>(passed), 0.0f, kLongestStepSeconds);
    const WaterLoopClock clock = MakeWaterLoopClock(seconds);
    g_lastSeconds = seconds;
    g_lastTiles = tiles;
    ++g_frames;
    g_timer.Begin(context);
    ClearBindings(context);
    context->CSSetConstantBuffers(0, 1, &g_resources.constants);
    for (size_t index = 0; index < g_tiles.size(); ++index)
    {
        if (tiles & (1u << index))
        {
            SimulateTile(context, index, clock, step);
            context->GenerateMips(g_resources.levels[index]);
        }
    }
    ID3D11Buffer* const noConstants = nullptr;
    context->CSSetConstantBuffers(0, 1, &noConstants);
    context->CSSetShader(nullptr, nullptr, 0);
    g_timer.End(context);
    return true;
}

void BindWaterWaves(ID3D11DeviceContext* context)
{
    ID3D11ShaderResourceView* const maps[2] = {g_resources.surface.read, g_resources.foam.read};
    context->PSSetShaderResources(kFirstMapSlot, 2, maps);
}

void ReportWaterWaves()
{
    unsigned measured = 0;
    const float cost = g_timer.TakeMilliseconds(measured);
    VF_LOG_INFO("mop:   waves made in %u frame(s), patterns 0x%03X, %.2f ms of the graphics card over %u measured",
                g_frames, g_lastTiles, cost, measured);
    g_frames = 0;
}
}
