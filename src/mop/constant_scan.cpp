#include "constant_scan.h"

#include "depth_selection.h"
#include "frame_inputs.h"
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
constexpr size_t kReportedCameras = 5;
constexpr size_t kReportedPositions = 4;
constexpr size_t kReportedSlots = 5;
constexpr unsigned kDumpBudget = 6;
constexpr UINT kDumpedBytes = 1024;
constexpr float kAgreement = 0.5f;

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
};

enum class SlotKind
{
    Position,
    ColumnView,
    RowView,
    Rotation
};

struct Slot
{
    SlotKind kind = SlotKind::Position;
    UINT size = 0;
    UINT offset = 0;
    unsigned writes = 0;
    unsigned changes = 0;
    float camera[3] = {};
    float values[16] = {};
    std::vector<unsigned char> contents;
};

using SlotKey = std::array<UINT, 3>;

MapFn g_realMap = nullptr;
UnmapFn g_realUnmap = nullptr;
std::map<ID3D11Resource*, Mapping> g_mapped;
std::map<VoteKey, Vote> g_cameras;
std::map<VoteKey, Vote> g_positions;
std::map<SlotKey, Slot> g_slots;
unsigned g_dumps = 0;
FrameMatrices g_matrices;
bool g_allowed = false;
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

void CastVote(std::map<VoteKey, Vote>& votes, const float* position)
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
}

void RecordSlot(SlotKind kind, const unsigned char* data, UINT size, UINT offset, const float* camera)
{
    const SlotKey key = {static_cast<UINT>(kind), size, offset};
    if (g_slots.size() >= kVoteLimit && g_slots.find(key) == g_slots.end())
    {
        return;
    }
    Slot& slot = g_slots[key];
    float values[16] = {};
    const UINT wanted = kind == SlotKind::Position ? 3 * sizeof(float) : sizeof(values);
    std::memcpy(values, data + offset, std::min(wanted, size - offset));
    const size_t compared = kind == SlotKind::Position ? 3 : 12;
    for (size_t index = 0; index < compared; ++index)
    {
        if (std::fabs(values[index] - slot.values[index]) > 0.001f)
        {
            ++slot.changes;
            break;
        }
    }
    slot.kind = kind;
    slot.size = size;
    slot.offset = offset;
    ++slot.writes;
    std::memcpy(slot.values, values, sizeof(values));
    if (camera)
    {
        std::memcpy(slot.camera, camera, sizeof(slot.camera));
    }
    if (kind == SlotKind::Position)
    {
        slot.contents.assign(data, data + std::min(size, kDumpedBytes));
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

bool IsAffineRowMatrix(const Matrix4& candidate)
{
    return std::fabs(candidate.m[3]) < 0.001f && std::fabs(candidate.m[7]) < 0.001f &&
           std::fabs(candidate.m[11]) < 0.001f && std::fabs(candidate.m[15] - 1.0f) < 0.001f;
}

void ScanColumnView(const unsigned char* data, UINT size, UINT offset)
{
    float rows[12];
    std::memcpy(rows, data + offset, sizeof(rows));
    float camera[3];
    if (!CameraFromColumnView(rows, camera))
    {
        return;
    }
    if (DistanceOf(camera) > 1.0f)
    {
        CastVote(g_cameras, camera);
        RecordSlot(SlotKind::ColumnView, data, size, offset, camera);
    }
    else if (!IsIdentityRotation(rows))
    {
        RecordSlot(SlotKind::Rotation, data, size, offset, camera);
    }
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
            CastVote(g_positions, value);
            RecordSlot(SlotKind::Position, data, size, offset, value);
        }
    }

    for (UINT offset = 0; offset + 12 * sizeof(float) <= size; offset += 16)
    {
        ScanColumnView(data, size, offset);
    }

    for (UINT offset = 0; offset + sizeof(Matrix4) <= size; offset += 16)
    {
        Matrix4 candidate;
        std::memcpy(candidate.m, data + offset, sizeof(candidate.m));
        const MatrixShape shape = ClassifyMatrix(candidate);
        float camera[3];
        if (shape == MatrixShape::View && IsAffineRowMatrix(candidate) && CameraFromView(candidate, camera) &&
            DistanceOf(camera) > 1.0f)
        {
            CastVote(g_cameras, camera);
            RecordSlot(SlotKind::RowView, data, size, offset, camera);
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
    if (SUCCEEDED(hr) && mapped && mapped->pData && subresource == 0 && type != D3D11_MAP_READ)
    {
        const UINT size = ConstantBufferSize(resource);
        if (size == kFrameBufferBytes || size == kCameraBufferBytes || (g_scanning && size > 0))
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
    if (subresource == 0)
    {
        const auto found = g_mapped.find(resource);
        if (found != g_mapped.end())
        {
            if (found->second.size == kFrameBufferBytes)
            {
                OfferFrameBuffer(found->second.data);
            }
            else if (found->second.size == kCameraBufferBytes)
            {
                OfferCameraBuffer(found->second.data);
            }
            if (g_scanning)
            {
                ScanBuffer(found->second.data, found->second.size);
            }
            g_mapped.erase(found);
        }
    }
    g_realUnmap(context, resource, subresource);
    SampleDepthRange(context);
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
    g_slots.clear();
    g_matrices = FrameMatrices();
    g_bestAspectError = 1.0e9f;
}

std::vector<const Vote*> Ranked(const std::map<VoteKey, Vote>& votes, size_t limit)
{
    std::vector<const Vote*> ranked;
    for (const auto& entry : votes)
    {
        if (entry.second.writes >= g_windowFrames / 2 && DistanceOf(entry.second.position) > 200.0f)
        {
            ranked.push_back(&entry.second);
        }
    }
    std::sort(ranked.begin(), ranked.end(),
              [](const Vote* left, const Vote* right) { return left->writes > right->writes; });
    if (ranked.size() > limit)
    {
        ranked.resize(limit);
    }
    return ranked;
}

bool Agree(const float* left, const float* right)
{
    const float difference[3] = {left[0] - right[0], left[1] - right[1], left[2] - right[2]};
    return DistanceOf(difference) < kAgreement;
}

const char* SlotName(SlotKind kind)
{
    switch (kind)
    {
    case SlotKind::Position: return "position";
    case SlotKind::ColumnView: return "column view";
    case SlotKind::RowView: return "row view";
    default: return "rotation only";
    }
}

std::vector<const Slot*> SteadySlots(SlotKind kind)
{
    std::vector<const Slot*> slots;
    for (const auto& entry : g_slots)
    {
        const Slot& slot = entry.second;
        if (slot.kind == kind && slot.writes >= g_windowFrames / 2 && slot.changes <= g_windowFrames)
        {
            slots.push_back(&slot);
        }
    }
    std::sort(slots.begin(), slots.end(),
              [](const Slot* left, const Slot* right) { return left->changes < right->changes; });
    return slots;
}

void ReportSlot(const Slot& slot)
{
    const float* v = slot.values;
    VF_LOG_INFO("mop:   %s in a %u byte buffer at %u, written %u, changed %u, camera %.2f %.2f %.2f",
                SlotName(slot.kind), slot.size, slot.offset, slot.writes, slot.changes, slot.camera[0], slot.camera[1],
                slot.camera[2]);
    if (slot.kind != SlotKind::Position)
    {
        VF_LOG_INFO("mop:     [%.5f %.5f %.5f %.5f] [%.5f %.5f %.5f %.5f] [%.5f %.5f %.5f %.5f]", v[0], v[1], v[2],
                    v[3], v[4], v[5], v[6], v[7], v[8], v[9], v[10], v[11]);
    }
}

void DumpContents(const Slot& slot)
{
    for (size_t offset = 0; offset + 4 * sizeof(float) <= slot.contents.size(); offset += 16)
    {
        float row[4];
        std::memcpy(row, slot.contents.data() + offset, sizeof(row));
        VF_LOG_INFO("mop:     %4u: %.6g %.6g %.6g %.6g", static_cast<unsigned>(offset), row[0], row[1], row[2],
                    row[3]);
    }
}

void EndWindow()
{
    g_scanning = false;
    g_mapped.clear();
    VF_LOG_INFO("mop: scan %u read %u constant buffer(s) in %u frames, map hooks renewed %u time(s)", g_window,
                g_buffersRead, g_windowFrames, g_hookRenewals);

    const std::vector<const Vote*> cameras = Ranked(g_cameras, kReportedCameras);
    for (const Vote* camera : cameras)
    {
        VF_LOG_INFO("mop:   camera implied by a view %.2f %.2f %.2f, written %u time(s)", camera->position[0],
                    camera->position[1], camera->position[2], camera->writes);
    }
    for (const Vote* position : Ranked(g_positions, kReportedPositions))
    {
        VF_LOG_INFO("mop:   position %.2f %.2f %.2f, written %u time(s)", position->position[0],
                    position->position[1], position->position[2], position->writes);
    }
    if (g_matrices.hasProjection)
    {
        const float* m = g_matrices.projection.m;
        VF_LOG_INFO("mop:   projection %.4f %.4f %.4f %.4f %.4f %.4f, aspect error %.5f", m[0], m[5], m[10], m[11],
                    m[14], m[15], g_bestAspectError);
    }

    const std::vector<const Slot*> positions = SteadySlots(SlotKind::Position);
    const Slot* agreed = nullptr;
    for (const SlotKind kind : {SlotKind::ColumnView, SlotKind::RowView, SlotKind::Rotation})
    {
        size_t shown = 0;
        for (const Slot* view : SteadySlots(kind))
        {
            const auto match = std::find_if(positions.begin(), positions.end(), [view](const Slot* position) {
                return Agree(position->camera, view->camera);
            });
            if (match != positions.end() && !agreed)
            {
                agreed = view;
                VF_LOG_INFO("mop:   the next view agrees with a position written on its own");
            }
            else if (shown >= kReportedSlots)
            {
                continue;
            }
            ++shown;
            ReportSlot(*view);
        }
    }

    size_t shown = 0;
    for (const Slot* position : positions)
    {
        if (shown++ >= kReportedSlots)
        {
            break;
        }
        ReportSlot(*position);
        const bool wanted = !agreed || Agree(agreed->camera, position->camera);
        if (wanted && position->changes <= 2 && g_dumps < kDumpBudget)
        {
            ++g_dumps;
            DumpContents(*position);
        }
    }

    if (agreed && agreed->kind == SlotKind::ColumnView)
    {
        g_matrices.view = Matrix4();
        std::memcpy(g_matrices.view.m, agreed->values, 12 * sizeof(float));
        g_matrices.view.m[15] = 1.0f;
        g_matrices.hasView = true;
        std::memcpy(g_matrices.cameraPosition, agreed->camera, sizeof(g_matrices.cameraPosition));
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
    VF_LOG_INFO("mop: Map and Unmap hooked for the frame inputs, constant scan %s", g_allowed ? "on" : "off");
}

void AllowConstantScan(bool allowed)
{
    g_allowed = allowed;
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
    else if (g_allowed && g_window < kWindowLimit && now >= g_nextWindow)
    {
        BeginWindow();
    }
}

const FrameMatrices& CapturedMatrices()
{
    return g_matrices;
}
}
