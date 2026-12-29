#include "constant_scan.h"

#include "vtable_hook.h"
#include "../log.h"

#include <cmath>
#include <cstring>
#include <map>

namespace mop
{
namespace
{
constexpr size_t kMapSlot = 14;
constexpr size_t kUnmapSlot = 15;
constexpr UINT kLargestScannedBuffer = 4096;
constexpr unsigned kDiscoveryFrames = 240;
constexpr unsigned kReportLimit = 12;

using MapFn = HRESULT(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Resource*, UINT, D3D11_MAP, UINT,
                                          D3D11_MAPPED_SUBRESOURCE*);
using UnmapFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Resource*, UINT);

MapFn g_realMap = nullptr;
UnmapFn g_realUnmap = nullptr;

struct Mapping
{
    void* data = nullptr;
    UINT size = 0;
};

struct Sighting
{
    unsigned count = 0;
    unsigned frame = 0;
    MatrixShape shape = MatrixShape::None;
    Matrix4 latest;
    float camera[3] = {};
    bool hasCamera = false;
    float aspect = 0.0f;
};

CRITICAL_SECTION g_lock;
bool g_lockReady = false;
std::map<ID3D11Resource*, Mapping> g_mapped;
std::map<ID3D11Resource*, UINT> g_constantBuffers;
std::map<unsigned long long, Sighting> g_sightings;

struct PositionSighting
{
    unsigned count = 0;
    float latest[3] = {};
    float largestStep = 0.0f;
    bool seen = false;
};

std::map<unsigned long long, PositionSighting> g_positions;
FrameMatrices g_matrices;
unsigned g_frame = 0;
float g_viewportAspect = 0.0f;
bool g_reported = false;

void EnsureLock()
{
    if (!g_lockReady)
    {
        InitializeCriticalSection(&g_lock);
        g_lockReady = true;
    }
}

UINT ConstantBufferSize(ID3D11Resource* resource)
{
    const auto found = g_constantBuffers.find(resource);
    if (found != g_constantBuffers.end())
    {
        return found->second;
    }

    ID3D11Buffer* buffer = nullptr;
    UINT size = 0;
    if (SUCCEEDED(resource->QueryInterface(__uuidof(ID3D11Buffer), reinterpret_cast<void**>(&buffer))))
    {
        D3D11_BUFFER_DESC description = {};
        buffer->GetDesc(&description);
        if ((description.BindFlags & D3D11_BIND_CONSTANT_BUFFER) != 0 &&
            description.ByteWidth <= kLargestScannedBuffer)
        {
            size = description.ByteWidth;
        }
        buffer->Release();
    }
    g_constantBuffers[resource] = size;
    return size;
}

unsigned long long SightingKey(ID3D11Resource* resource, UINT offset)
{
    return (reinterpret_cast<unsigned long long>(resource) << 8) ^ offset;
}

bool LooksLikeWorldPosition(const float* value)
{
    for (int axis = 0; axis < 3; ++axis)
    {
        const float magnitude = std::fabs(value[axis]);
        if (!(magnitude < 1.0e6f) || magnitude > 64000.0f)
        {
            return false;
        }
    }
    const float horizontal = std::fabs(value[0]) > std::fabs(value[1]) ? std::fabs(value[0]) : std::fabs(value[1]);
    return horizontal > 200.0f && std::fabs(value[2]) < 4000.0f;
}

void ScanPositions(ID3D11Resource* resource, const unsigned char* data, UINT size)
{
    for (UINT offset = 0; offset + 3 * sizeof(float) <= size; offset += 4)
    {
        float value[3];
        std::memcpy(value, data + offset, sizeof(value));
        if (!LooksLikeWorldPosition(value))
        {
            continue;
        }

        PositionSighting& sighting = g_positions[SightingKey(resource, offset)];
        if (sighting.seen)
        {
            float step = 0.0f;
            for (int axis = 0; axis < 3; ++axis)
            {
                const float delta = std::fabs(value[axis] - sighting.latest[axis]);
                if (delta > step)
                {
                    step = delta;
                }
            }
            if (step > sighting.largestStep)
            {
                sighting.largestStep = step;
            }
        }
        sighting.seen = true;
        sighting.count += 1;
        std::memcpy(sighting.latest, value, sizeof(value));
    }
}

void ScanBuffer(ID3D11Resource* resource, const unsigned char* data, UINT size)
{
    ScanPositions(resource, data, size);
    for (UINT offset = 0; offset + sizeof(Matrix4) <= size; offset += 16)
    {
        Matrix4 candidate;
        std::memcpy(candidate.m, data + offset, sizeof(candidate.m));

        const MatrixShape shape = ClassifyMatrix(candidate);
        if (shape == MatrixShape::None)
        {
            continue;
        }

        Sighting& sighting = g_sightings[SightingKey(resource, offset)];
        sighting.count += 1;
        sighting.frame = g_frame;
        sighting.shape = shape;

        sighting.latest = candidate;
        if (shape == MatrixShape::Projection && candidate.m[0] != 0.0f)
        {
            sighting.aspect = candidate.m[5] / candidate.m[0];
        }
        if (shape == MatrixShape::View)
        {
            sighting.hasCamera = CameraFromView(candidate, sighting.camera);
        }
        g_matrices.frame = g_frame;
    }
}

HRESULT STDMETHODCALLTYPE MapWrapper(ID3D11DeviceContext* context, ID3D11Resource* resource, UINT subresource,
                                     D3D11_MAP type, UINT flags, D3D11_MAPPED_SUBRESOURCE* mapped)
{
    const HRESULT hr = g_realMap(context, resource, subresource, type, flags, mapped);
    if (FAILED(hr) || !mapped || subresource != 0 || g_frame > kDiscoveryFrames)
    {
        return hr;
    }

    EnsureLock();
    EnterCriticalSection(&g_lock);
    const UINT size = ConstantBufferSize(resource);
    if (size > 0)
    {
        Mapping record;
        record.data = mapped->pData;
        record.size = size;
        g_mapped[resource] = record;
    }
    LeaveCriticalSection(&g_lock);
    return hr;
}

void STDMETHODCALLTYPE UnmapWrapper(ID3D11DeviceContext* context, ID3D11Resource* resource, UINT subresource)
{
    if (subresource == 0 && g_frame <= kDiscoveryFrames)
    {
        EnsureLock();
        EnterCriticalSection(&g_lock);
        const auto found = g_mapped.find(resource);
        if (found != g_mapped.end() && found->second.data)
        {
            ScanBuffer(resource, static_cast<const unsigned char*>(found->second.data), found->second.size);
            g_mapped.erase(found);
        }
        LeaveCriticalSection(&g_lock);
    }
    g_realUnmap(context, resource, subresource);
}
}

void InstallConstantScan(ID3D11DeviceContext* context)
{
    if (!context || g_realMap)
    {
        return;
    }

    void* map = HookVtableSlot(context, kMapSlot, reinterpret_cast<void*>(&MapWrapper));
    void* unmap = HookVtableSlot(context, kUnmapSlot, reinterpret_cast<void*>(&UnmapWrapper));
    if (!map || !unmap)
    {
        VF_LOG_ERROR("mop: the device context's Map could not be hooked for the constant scan");
        return;
    }

    g_realMap = reinterpret_cast<MapFn>(map);
    g_realUnmap = reinterpret_cast<UnmapFn>(unmap);
    VF_LOG_INFO("mop: Map and Unmap hooked; scanning constant buffers for %u frames", kDiscoveryFrames);
}

void BeginConstantScanFrame()
{
    ++g_frame;
}

void SetConstantScanAspect(float aspect)
{
    g_viewportAspect = aspect;
}

void ReportConstantScan()
{
    if (g_reported || g_frame <= kDiscoveryFrames || !g_realMap)
    {
        return;
    }
    g_reported = true;

    EnsureLock();
    EnterCriticalSection(&g_lock);

    VF_LOG_INFO("mop: constant scan over %u frames found %u steady matrix slot(s) and %u world-position slot(s)",
                g_frame, static_cast<unsigned>(g_sightings.size()), static_cast<unsigned>(g_positions.size()));

    unsigned positionsShown = 0;
    for (const auto& entry : g_positions)
    {
        const PositionSighting& sighting = entry.second;
        if (sighting.count * 4 < g_frame || positionsShown >= kReportLimit)
        {
            continue;
        }
        ++positionsShown;
        VF_LOG_INFO("mop:   world position candidate %.1f %.1f %.1f, written %u time(s), largest step %.1f",
                    sighting.latest[0], sighting.latest[1], sighting.latest[2], sighting.count,
                    sighting.largestStep);
    }

    const FrameMatrices empty;
    g_matrices = empty;

    float bestCameraDistance = 0.0f;
    float bestAspectError = 1.0e9f;

    unsigned shown = 0;
    for (const auto& entry : g_sightings)
    {
        const Sighting& sighting = entry.second;
        if (sighting.count < 8)
        {
            continue;
        }

        if (sighting.shape == MatrixShape::View && sighting.hasCamera)
        {
            const float distance = std::sqrt(sighting.camera[0] * sighting.camera[0] +
                                             sighting.camera[1] * sighting.camera[1] +
                                             sighting.camera[2] * sighting.camera[2]);
            if (shown < kReportLimit)
            {
                ++shown;
                VF_LOG_INFO("mop:   view written %u time(s), camera %.1f %.1f %.1f, %.0f from the origin",
                            sighting.count, sighting.camera[0], sighting.camera[1], sighting.camera[2], distance);
            }
            if (distance > bestCameraDistance)
            {
                bestCameraDistance = distance;
                g_matrices.view = sighting.latest;
                g_matrices.hasView = true;
                g_matrices.cameraPosition[0] = sighting.camera[0];
                g_matrices.cameraPosition[1] = sighting.camera[1];
                g_matrices.cameraPosition[2] = sighting.camera[2];
                g_matrices.hasCamera = true;
            }
        }
        else if (sighting.shape == MatrixShape::Projection)
        {
            const float error = sighting.aspect > g_viewportAspect ? sighting.aspect - g_viewportAspect
                                                                   : g_viewportAspect - sighting.aspect;
            if (shown < kReportLimit)
            {
                ++shown;
                VF_LOG_INFO("mop:   projection written %u time(s), aspect %.4f against the viewport's %.4f",
                            sighting.count, sighting.aspect, g_viewportAspect);
            }
            if (error < bestAspectError)
            {
                bestAspectError = error;
                g_matrices.projection = sighting.latest;
                g_matrices.hasProjection = true;
            }
        }
    }

    if (g_matrices.hasProjection)
    {
        VF_LOG_INFO("mop: chosen projection %.4f %.4f %.4f %.4f %.4f %.4f, aspect error %.5f",
                    g_matrices.projection.m[0], g_matrices.projection.m[5], g_matrices.projection.m[10],
                    g_matrices.projection.m[11], g_matrices.projection.m[14], g_matrices.projection.m[15],
                    bestAspectError);
    }
    if (g_matrices.hasCamera)
    {
        VF_LOG_INFO("mop: chosen camera %.2f %.2f %.2f, %.0f from the origin", g_matrices.cameraPosition[0],
                    g_matrices.cameraPosition[1], g_matrices.cameraPosition[2], bestCameraDistance);
    }

    LeaveCriticalSection(&g_lock);
}

const FrameMatrices& CapturedMatrices()
{
    return g_matrices;
}
}
