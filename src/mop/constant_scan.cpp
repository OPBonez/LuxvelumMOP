#include "constant_scan.h"

#include "vtable_hook.h"
#include "../log.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <vector>

namespace mop
{
namespace
{
constexpr size_t kMapSlot = 14;
constexpr size_t kUnmapSlot = 15;
constexpr UINT kLargestScannedBuffer = 4096;
constexpr unsigned kWindowFrames = 90;
constexpr ULONGLONG kWindowSpacingMs = 8000;
constexpr unsigned kWindowLimit = 40;
constexpr size_t kVoteLimit = 20000;
constexpr size_t kReportedByWrites = 4;
constexpr size_t kReportedByDistance = 3;
constexpr size_t kReportedPositions = 8;

using MapFn = HRESULT(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Resource*, UINT, D3D11_MAP, UINT,
                                          D3D11_MAPPED_SUBRESOURCE*);
using UnmapFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Resource*, UINT);
using VoteKey = std::array<int, 3>;

struct Mapping
{
    const unsigned char* data = nullptr;
    UINT size = 0;
};

struct Vote
{
    unsigned writes = 0;
    float position[3] = {};
    Matrix4 matrix;
};

MapFn g_realMap = nullptr;
UnmapFn g_realUnmap = nullptr;
std::map<ID3D11Resource*, Mapping> g_mapped;
std::map<VoteKey, Vote> g_cameras;
std::map<VoteKey, Vote> g_positions;
FrameMatrices g_matrices;
bool g_scanning = false;
unsigned g_window = 0;
unsigned g_windowFrames = 0;
unsigned g_buffersRead = 0;
unsigned g_hookRenewals = 0;
ULONGLONG g_nextWindow = 0;
float g_viewportAspect = 0.0f;
float g_bestAspectError = 1.0e9f;

UINT ConstantBufferSize(ID3D11Resource* resource)
{
    D3D11_RESOURCE_DIMENSION dimension = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    resource->GetType(&dimension);
    if (dimension != D3D11_RESOURCE_DIMENSION_BUFFER)
    {
        return 0;
    }
    D3D11_BUFFER_DESC description = {};
    static_cast<ID3D11Buffer*>(resource)->GetDesc(&description);
    const bool constants = (description.BindFlags & D3D11_BIND_CONSTANT_BUFFER) != 0;
    return constants && description.ByteWidth <= kLargestScannedBuffer ? description.ByteWidth : 0;
}

float DistanceOf(const float* position)
{
    return std::sqrt(position[0] * position[0] + position[1] * position[1] + position[2] * position[2]);
}

void CastVote(std::map<VoteKey, Vote>& votes, const float* position, const Matrix4* matrix)
{
    const VoteKey key = {static_cast<int>(std::lround(position[0])), static_cast<int>(std::lround(position[1])),
                         static_cast<int>(std::lround(position[2]))};
    if (votes.size() >= kVoteLimit && votes.find(key) == votes.end())
    {
        return;
    }
    Vote& vote = votes[key];
    ++vote.writes;
    std::memcpy(vote.position, position, sizeof(vote.position));
    if (matrix)
    {
        vote.matrix = *matrix;
    }
}

bool LooksLikeWorldPosition(const float* value)
{
    for (int axis = 0; axis < 3; ++axis)
    {
        const float magnitude = std::fabs(value[axis]);
        if (!(magnitude > 0.01f && magnitude < 20000.0f))
        {
            return false;
        }
    }
    const bool whole = value[0] == std::floor(value[0]) && value[1] == std::floor(value[1]) &&
                       value[2] == std::floor(value[2]);
    return !whole && std::max(std::fabs(value[0]), std::fabs(value[1])) > 200.0f && std::fabs(value[2]) < 4000.0f;
}

void ScanBuffer(const unsigned char* mapped, UINT size)
{
    unsigned char data[kLargestScannedBuffer];
    std::memcpy(data, mapped, size);
    ++g_buffersRead;

    for (UINT offset = 0; offset + 3 * sizeof(float) <= size; offset += 16)
    {
        float value[3];
        std::memcpy(value, data + offset, sizeof(value));
        if (LooksLikeWorldPosition(value))
        {
            CastVote(g_positions, value, nullptr);
        }
    }

    for (UINT offset = 0; offset + sizeof(Matrix4) <= size; offset += 16)
    {
        Matrix4 candidate;
        std::memcpy(candidate.m, data + offset, sizeof(candidate.m));
        const MatrixShape shape = ClassifyMatrix(candidate);
        if (shape == MatrixShape::View)
        {
            float camera[3];
            if (CameraFromView(candidate, camera))
            {
                CastVote(g_cameras, camera, &candidate);
            }
        }
        else if (shape == MatrixShape::Projection && candidate.m[0] != 0.0f)
        {
            const float error = std::fabs(candidate.m[5] / candidate.m[0] - g_viewportAspect);
            if (error <= g_bestAspectError)
            {
                g_bestAspectError = error;
                g_matrices.projection = candidate;
                g_matrices.hasProjection = true;
            }
        }
    }
}

HRESULT STDMETHODCALLTYPE MapWrapper(ID3D11DeviceContext* context, ID3D11Resource* resource, UINT subresource,
                                     D3D11_MAP type, UINT flags, D3D11_MAPPED_SUBRESOURCE* mapped)
{
    const HRESULT hr = g_realMap(context, resource, subresource, type, flags, mapped);
    if (g_scanning && SUCCEEDED(hr) && mapped && mapped->pData && subresource == 0)
    {
        const UINT size = ConstantBufferSize(resource);
        if (size > 0)
        {
            Mapping record;
            record.data = static_cast<const unsigned char*>(mapped->pData);
            record.size = size;
            g_mapped[resource] = record;
        }
    }
    return hr;
}

void STDMETHODCALLTYPE UnmapWrapper(ID3D11DeviceContext* context, ID3D11Resource* resource, UINT subresource)
{
    if (g_scanning && subresource == 0)
    {
        const auto found = g_mapped.find(resource);
        if (found != g_mapped.end())
        {
            ScanBuffer(found->second.data, found->second.size);
            g_mapped.erase(found);
        }
    }
    g_realUnmap(context, resource, subresource);
}

void BeginWindow()
{
    g_scanning = true;
    ++g_window;
    g_windowFrames = 0;
    g_buffersRead = 0;
    g_mapped.clear();
    g_cameras.clear();
    g_positions.clear();
    g_matrices = FrameMatrices();
    g_bestAspectError = 1.0e9f;
}

std::vector<const Vote*> Ranked(const std::map<VoteKey, Vote>& votes, bool byDistance, size_t limit)
{
    std::vector<const Vote*> ranked;
    for (const auto& entry : votes)
    {
        if (entry.second.writes >= g_windowFrames / 2)
        {
            ranked.push_back(&entry.second);
        }
    }
    std::sort(ranked.begin(), ranked.end(), [byDistance](const Vote* left, const Vote* right) {
        return byDistance ? DistanceOf(left->position) > DistanceOf(right->position) : left->writes > right->writes;
    });
    if (ranked.size() > limit)
    {
        ranked.resize(limit);
    }
    return ranked;
}

void ReportVotes(const char* label, const std::vector<const Vote*>& votes)
{
    for (const Vote* vote : votes)
    {
        VF_LOG_INFO("mop:   %s %.2f %.2f %.2f, written %u time(s)", label, vote->position[0], vote->position[1],
                    vote->position[2], vote->writes);
    }
}

void EndWindow()
{
    g_scanning = false;
    g_mapped.clear();
    VF_LOG_INFO("mop: scan %u read %u constant buffer(s) in %u frames, %u view position(s), %u world position(s), "
                "map hooks renewed %u time(s)",
                g_window, g_buffersRead, g_windowFrames, static_cast<unsigned>(g_cameras.size()),
                static_cast<unsigned>(g_positions.size()), g_hookRenewals);
    ReportVotes("view, most written,", Ranked(g_cameras, false, kReportedByWrites));
    const std::vector<const Vote*> farthest = Ranked(g_cameras, true, kReportedByDistance);
    ReportVotes("view, farthest out,", farthest);
    ReportVotes("position", Ranked(g_positions, false, kReportedPositions));
    if (g_matrices.hasProjection)
    {
        const float* m = g_matrices.projection.m;
        VF_LOG_INFO("mop:   projection %.4f %.4f %.4f %.4f %.4f %.4f, aspect error %.5f", m[0], m[5], m[10], m[11],
                    m[14], m[15], g_bestAspectError);
    }
    if (!farthest.empty())
    {
        g_matrices.view = farthest.front()->matrix;
        g_matrices.hasView = true;
        std::memcpy(g_matrices.cameraPosition, farthest.front()->position, sizeof(g_matrices.cameraPosition));
        g_matrices.hasCamera = true;
    }
}

void RenewHooks(ID3D11DeviceContext* context)
{
    void* map = reinterpret_cast<void*>(g_realMap);
    if (RenewVtableSlot(context, kMapSlot, reinterpret_cast<void*>(&MapWrapper), map))
    {
        g_realMap = reinterpret_cast<MapFn>(map);
        ++g_hookRenewals;
    }
    void* unmap = reinterpret_cast<void*>(g_realUnmap);
    if (RenewVtableSlot(context, kUnmapSlot, reinterpret_cast<void*>(&UnmapWrapper), unmap))
    {
        g_realUnmap = reinterpret_cast<UnmapFn>(unmap);
        ++g_hookRenewals;
    }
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
    VF_LOG_INFO("mop: Map and Unmap hooked; scanning %u frames of constant buffers every %u seconds", kWindowFrames,
                static_cast<unsigned>(kWindowSpacingMs / 1000));
}

void SetConstantScanAspect(float aspect)
{
    g_viewportAspect = aspect;
}

void AdvanceConstantScan(ID3D11DeviceContext* context)
{
    if (!context || !g_realMap || !g_realUnmap)
    {
        return;
    }
    RenewHooks(context);

    const ULONGLONG now = GetTickCount64();
    if (g_scanning)
    {
        if (++g_windowFrames >= kWindowFrames)
        {
            EndWindow();
            g_nextWindow = now + kWindowSpacingMs;
        }
    }
    else if (g_window < kWindowLimit && now >= g_nextWindow)
    {
        BeginWindow();
    }
}

const FrameMatrices& CapturedMatrices()
{
    return g_matrices;
}
}
