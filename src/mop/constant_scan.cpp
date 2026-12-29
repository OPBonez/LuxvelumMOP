#include "constant_scan.h"

#include "vtable_hook.h"
#include "../log.h"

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
};

CRITICAL_SECTION g_lock;
bool g_lockReady = false;
std::map<ID3D11Resource*, Mapping> g_mapped;
std::map<ID3D11Resource*, UINT> g_constantBuffers;
std::map<unsigned long long, Sighting> g_sightings;
FrameMatrices g_matrices;
unsigned g_frame = 0;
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

void ScanBuffer(ID3D11Resource* resource, const unsigned char* data, UINT size)
{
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

        if (shape == MatrixShape::Projection)
        {
            g_matrices.projection = candidate;
            g_matrices.hasProjection = true;
        }
        else if (shape == MatrixShape::View)
        {
            g_matrices.view = candidate;
            g_matrices.hasView = true;
            g_matrices.hasCamera = CameraFromView(candidate, g_matrices.cameraPosition);
        }
        else if (shape == MatrixShape::ViewProjection)
        {
            g_matrices.viewProjection = candidate;
            g_matrices.hasViewProjection = true;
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

void ReportConstantScan()
{
    if (g_reported || g_frame <= kDiscoveryFrames || !g_realMap)
    {
        return;
    }
    g_reported = true;

    EnsureLock();
    EnterCriticalSection(&g_lock);

    VF_LOG_INFO("mop: constant scan over %u frames found %u steady matrix slot(s)", g_frame,
                static_cast<unsigned>(g_sightings.size()));

    unsigned shown = 0;
    for (const auto& entry : g_sightings)
    {
        if (entry.second.count < 8 || shown >= kReportLimit)
        {
            continue;
        }
        ++shown;
        VF_LOG_INFO("mop:   a %s matrix was written %u time(s), last in frame %u",
                    MatrixShapeName(entry.second.shape), entry.second.count, entry.second.frame);
    }

    if (g_matrices.hasProjection)
    {
        VF_LOG_INFO("mop: projection %.4f %.4f %.4f %.4f / %.4f %.4f", g_matrices.projection.m[0],
                    g_matrices.projection.m[5], g_matrices.projection.m[10], g_matrices.projection.m[11],
                    g_matrices.projection.m[14], g_matrices.projection.m[15]);
    }
    if (g_matrices.hasCamera)
    {
        VF_LOG_INFO("mop: camera position %.2f %.2f %.2f", g_matrices.cameraPosition[0], g_matrices.cameraPosition[1],
                    g_matrices.cameraPosition[2]);
    }
    VF_LOG_INFO("mop: shapes seen: projection %s, view %s, view-projection %s",
                g_matrices.hasProjection ? "yes" : "no", g_matrices.hasView ? "yes" : "no",
                g_matrices.hasViewProjection ? "yes" : "no");

    LeaveCriticalSection(&g_lock);
}

const FrameMatrices& CapturedMatrices()
{
    return g_matrices;
}
}
