#include "depth_selection.h"

#include "effect_fog.h"
#include "frame_inputs.h"
#include "ground_level.h"
#include "interface_start.h"
#include "scene_copy.h"
#include "vtable_hook.h"
#include "water_depth.h"
#include "../log.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace mop
{
namespace
{
constexpr size_t kOMSetRenderTargetsSlot = 33;
constexpr unsigned kMaxBoundaries = 48;
constexpr unsigned kProbeRows = 16;
constexpr unsigned kProbeInterval = 120;
constexpr unsigned kProbeCooldown = 15;
constexpr unsigned kReadbackDelay = 3;
constexpr unsigned kProbeReportLimit = 24;
constexpr float kLeastCoverage = 0.02f;
constexpr float kKeptCoverage = 0.95f;
constexpr unsigned kMaxDepthRanges = 12;
constexpr unsigned kGlowDivisor = 4;
constexpr unsigned kLandmarkMemory = 60;
constexpr unsigned kWorldBoundaries = 6;
constexpr unsigned kMissedMapLimit = 4;
constexpr unsigned kTallyFrames = 1800;
constexpr unsigned kGroundColumnStep = 16;
constexpr float kMeasuredWorldFarthest = 0.94f;
constexpr float kLeastWorldSpan = 0.5f;
constexpr float kSameDepth = 1.0e-5f;
constexpr int kNoBoundary = -1;
constexpr int kAtPresent = -2;

using SetRenderTargetsFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, ID3D11RenderTargetView* const*,
                                                    ID3D11DepthStencilView*);

enum class ProbeState
{
    Idle,
    Recording,
    Waiting
};

SceneFinishedFn g_sceneFinished = nullptr;
ID3D11Resource* g_backBuffer = nullptr;
bool g_copiedThisFrame = false;
bool g_finishedThisFrame = false;
FrameInputs g_probeInputs;
std::vector<ID3D11Resource*> g_mapTargets;
std::string g_frameMap;
bool g_reportedMap = false;
unsigned g_missedMaps = 0;
bool g_landmarkSeen = false;
unsigned g_landmarkFrame = 0;
unsigned g_worldFrames = 0;
unsigned g_landmarkFrames = 0;
unsigned g_mapSteps = 0;
bool g_mapCopySeen = false;

struct RangeSighting
{
    DepthRange range;
    unsigned count = 0;
};

SetRenderTargetsFn g_realSetRenderTargets = nullptr;
RangeSighting g_ranges[kMaxDepthRanges];
unsigned g_rangeCount = 0;
DepthRange g_worldRange = {0.0f, kMeasuredWorldFarthest};
bool g_worldRangeSeen = false;
bool g_allowed = true;
bool g_suspended = false;
unsigned g_expectedWidth = 0;
unsigned g_expectedHeight = 0;

ID3D11Texture2D* g_bound = nullptr;
ID3D11Texture2D* g_lastScene = nullptr;
unsigned g_boundary = 0;
int g_chosen = kNoBoundary;
unsigned g_frame = 0;
unsigned g_hookRenewals = 0;

ID3D11Texture2D* g_snapshot = nullptr;
ID3D11ShaderResourceView* g_snapshotView = nullptr;
D3D11_TEXTURE2D_DESC g_snapshotShape = {};
bool g_snapshotFilled = false;
SceneDepthChoice g_choice;

ProbeState g_probe = ProbeState::Idle;
ID3D11Texture2D* g_probeStaging = nullptr;
ID3D11Texture2D* g_probeScratch = nullptr;
D3D11_TEXTURE2D_DESC g_probeShape = {};
unsigned g_probeFrame = 0;
unsigned g_probeRecorded = 0;
unsigned g_probeBoundaries = 0;
bool g_probeAtPresent = false;
unsigned g_probeReports = 0;
unsigned g_reportedBoundaries = 0;
int g_reportedChoice = kNoBoundary;
bool g_reportedUnprobeable = false;

template <typename T>
void SafeRelease(T*& object)
{
    if (object)
    {
        object->Release();
        object = nullptr;
    }
}

bool SameShape(const D3D11_TEXTURE2D_DESC& left, const D3D11_TEXTURE2D_DESC& right)
{
    return left.Width == right.Width && left.Height == right.Height && left.Format == right.Format &&
           left.SampleDesc.Count == right.SampleDesc.Count && left.MipLevels == right.MipLevels &&
           left.ArraySize == right.ArraySize;
}

ID3D11Texture2D* CreateCopy(ID3D11Texture2D* source, D3D11_TEXTURE2D_DESC shape)
{
    ID3D11Device* device = nullptr;
    source->GetDevice(&device);
    if (!device)
    {
        return nullptr;
    }
    shape.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    shape.Usage = D3D11_USAGE_DEFAULT;
    shape.CPUAccessFlags = 0;
    shape.MiscFlags = 0;
    ID3D11Texture2D* copy = nullptr;
    device->CreateTexture2D(&shape, nullptr, &copy);
    device->Release();
    return copy;
}

bool EnsureSnapshot(ID3D11Texture2D* source)
{
    D3D11_TEXTURE2D_DESC shape = {};
    source->GetDesc(&shape);
    if (g_snapshotView && SameShape(shape, g_snapshotShape))
    {
        return true;
    }
    SafeRelease(g_snapshotView);
    SafeRelease(g_snapshot);
    g_snapshotFilled = false;

    D3D11_SHADER_RESOURCE_VIEW_DESC description = {};
    description.Format = ShaderFormatFor(shape.Format);
    if (description.Format == DXGI_FORMAT_UNKNOWN)
    {
        return false;
    }
    description.ViewDimension =
        shape.SampleDesc.Count > 1 ? D3D11_SRV_DIMENSION_TEXTURE2DMS : D3D11_SRV_DIMENSION_TEXTURE2D;
    if (shape.SampleDesc.Count == 1)
    {
        description.Texture2D.MipLevels = 1;
    }

    g_snapshot = CreateCopy(source, shape);
    if (!g_snapshot)
    {
        return false;
    }
    ID3D11Device* device = nullptr;
    source->GetDevice(&device);
    const HRESULT hr = device->CreateShaderResourceView(g_snapshot, &description, &g_snapshotView);
    device->Release();
    if (FAILED(hr))
    {
        SafeRelease(g_snapshot);
        return false;
    }
    g_snapshotShape = shape;
    return true;
}

void TakeSnapshot(ID3D11DeviceContext* context, ID3D11Texture2D* source)
{
    if (EnsureSnapshot(source))
    {
        context->CopyResource(g_snapshot, source);
        g_snapshotFilled = true;
        g_copiedThisFrame = true;
        LatchFrameInputs();
    }
}

bool Probeable(const D3D11_TEXTURE2D_DESC& shape)
{
    return shape.SampleDesc.Count == 1 && shape.MipLevels == 1 && shape.ArraySize == 1 &&
           (shape.Format == DXGI_FORMAT_R24G8_TYPELESS || shape.Format == DXGI_FORMAT_R32_TYPELESS);
}

bool EnsureProbe(ID3D11Texture2D* source)
{
    D3D11_TEXTURE2D_DESC shape = {};
    source->GetDesc(&shape);
    if (g_probeStaging && g_probeScratch && SameShape(shape, g_probeShape))
    {
        return true;
    }
    if (!Probeable(shape))
    {
        if (!g_reportedUnprobeable)
        {
            g_reportedUnprobeable = true;
            VF_LOG_ERROR("mop: the scene depth cannot be measured, format %d with %u sample(s)",
                         static_cast<int>(shape.Format), shape.SampleDesc.Count);
        }
        return false;
    }
    SafeRelease(g_probeStaging);
    SafeRelease(g_probeScratch);

    ID3D11Device* device = nullptr;
    source->GetDevice(&device);
    D3D11_TEXTURE2D_DESC staging = shape;
    staging.Height = kProbeRows * kMaxBoundaries;
    staging.BindFlags = 0;
    staging.Usage = D3D11_USAGE_STAGING;
    staging.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    staging.MiscFlags = 0;
    device->CreateTexture2D(&staging, nullptr, &g_probeStaging);
    device->Release();
    g_probeScratch = CreateCopy(source, shape);
    if (!g_probeStaging || !g_probeScratch)
    {
        SafeRelease(g_probeStaging);
        SafeRelease(g_probeScratch);
        return false;
    }
    g_probeShape = shape;
    return true;
}

void RecordProbe(ID3D11DeviceContext* context, ID3D11Texture2D* source)
{
    if (g_probeRecorded >= kMaxBoundaries || !EnsureProbe(source))
    {
        return;
    }
    context->CopyResource(g_probeScratch, source);
    for (unsigned row = 0; row < kProbeRows; ++row)
    {
        const UINT line = (2 * row + 1) * g_probeShape.Height / (2 * kProbeRows);
        const D3D11_BOX box = {0, line, 0, g_probeShape.Width, line + 1, 1};
        context->CopySubresourceRegion(g_probeStaging, 0, 0, g_probeRecorded * kProbeRows + row, 0, g_probeScratch, 0,
                                       &box);
    }
    ++g_probeRecorded;
}

float CoverageOf(const D3D11_MAPPED_SUBRESOURCE& mapped, unsigned record)
{
    unsigned covered = 0;
    for (unsigned row = 0; row < kProbeRows; ++row)
    {
        const auto* line = static_cast<const unsigned char*>(mapped.pData) +
                           static_cast<size_t>(record * kProbeRows + row) * mapped.RowPitch;
        for (unsigned column = 0; column < g_probeShape.Width; ++column)
        {
            if (g_probeShape.Format == DXGI_FORMAT_R24G8_TYPELESS)
            {
                covered += (reinterpret_cast<const unsigned*>(line)[column] & 0x00FFFFFFu) != 0x00FFFFFFu;
            }
            else
            {
                covered += reinterpret_cast<const float*>(line)[column] < 1.0f;
            }
        }
    }
    return static_cast<float>(covered) / static_cast<float>(kProbeRows * g_probeShape.Width);
}

bool SameRange(const DepthRange& left, const DepthRange& right)
{
    return std::fabs(left.nearest - right.nearest) < kSameDepth &&
           std::fabs(left.farthest - right.farthest) < kSameDepth;
}

void ChooseWorldRange()
{
    const RangeSighting* best = nullptr;
    for (unsigned index = 0; index < g_rangeCount; ++index)
    {
        const RangeSighting& sighting = g_ranges[index];
        const float span = sighting.range.farthest - sighting.range.nearest;
        const bool partial = sighting.range.farthest < 1.0f - kSameDepth;
        if (partial && span >= kLeastWorldSpan && (!best || sighting.count > best->count))
        {
            best = &sighting;
        }
    }
    if (!best || (g_worldRangeSeen && SameRange(best->range, g_worldRange)))
    {
        return;
    }
    g_worldRange = best->range;
    g_worldRangeSeen = true;
    for (unsigned index = 0; index < g_rangeCount; ++index)
    {
        const RangeSighting& sighting = g_ranges[index];
        VF_LOG_INFO("mop: depth range %.6f to %.6f, seen %u time(s)%s", sighting.range.nearest,
                    sighting.range.farthest, sighting.count, &sighting == best ? ", taken as the world's" : "");
    }
}

void ReportProbe(const float* coverage)
{
    if (g_probeReports >= kProbeReportLimit ||
        (g_probeReports > 0 && std::abs(static_cast<int>(g_reportedBoundaries) -
                                        static_cast<int>(g_probeBoundaries)) <= 1 &&
         std::abs(g_reportedChoice - g_chosen) <= 1 && (g_reportedChoice < 0) == (g_chosen < 0)))
    {
        return;
    }
    ++g_probeReports;
    g_reportedBoundaries = g_probeBoundaries;
    g_reportedChoice = g_chosen;

    std::string line;
    for (unsigned record = 0; record < g_probeRecorded; ++record)
    {
        char entry[32];
        const bool present = g_probeAtPresent && record + 1 == g_probeRecorded;
        if (present)
        {
            snprintf(entry, sizeof(entry), " Present:%.0f%%", coverage[record] * 100.0f);
        }
        else
        {
            snprintf(entry, sizeof(entry), " %u:%.0f%%", record, coverage[record] * 100.0f);
        }
        line += entry;
    }
    VF_LOG_INFO("mop: frame %u, scene depth coverage at each target change:%s", g_probeFrame, line.c_str());
    if (g_chosen == kNoBoundary)
    {
        VF_LOG_INFO("mop:   nothing to copy, the scene depth stayed empty all frame");
    }
    else if (g_chosen == kAtPresent)
    {
        VF_LOG_INFO("mop:   copying at Present, target hook renewed %u time(s)", g_hookRenewals);
    }
    else
    {
        VF_LOG_INFO("mop:   copying at target change %d, target hook renewed %u time(s)", g_chosen, g_hookRenewals);
    }
}

float TexelDepth(const D3D11_MAPPED_SUBRESOURCE& mapped, unsigned line, unsigned column)
{
    const auto* row = static_cast<const unsigned char*>(mapped.pData) + static_cast<size_t>(line) * mapped.RowPitch;
    if (g_probeShape.Format == DXGI_FORMAT_R24G8_TYPELESS)
    {
        return static_cast<float>(reinterpret_cast<const unsigned*>(row)[column] & 0x00FFFFFFu) / 16777215.0f;
    }
    return reinterpret_cast<const float*>(row)[column];
}

void MeasureGround(const D3D11_MAPPED_SUBRESOURCE& mapped, unsigned record)
{
    if (!g_probeInputs.valid)
    {
        return;
    }
    BeginGroundSample(g_probeInputs, g_worldRange);
    for (unsigned row = 0; row < kProbeRows; ++row)
    {
        const float down = (2.0f * static_cast<float>(row) + 1.0f) / (2.0f * static_cast<float>(kProbeRows));
        for (unsigned column = 0; column < g_probeShape.Width; column += kGroundColumnStep)
        {
            const float across = (static_cast<float>(column) + 0.5f) / static_cast<float>(g_probeShape.Width);
            AddGroundTexel(TexelDepth(mapped, record * kProbeRows + row, column), across, down);
        }
    }
    EndGroundSample();
}

ID3D11Resource* ResourceOf(ID3D11RenderTargetView* view)
{
    ID3D11Resource* resource = nullptr;
    if (view)
    {
        view->GetResource(&resource);
        if (resource)
        {
            resource->Release();
        }
    }
    return resource;
}

void MapFrameStep(ID3D11RenderTargetView* view, ID3D11DepthStencilView* depth)
{
    if (SceneCopyHappened() && !g_mapCopySeen)
    {
        g_mapCopySeen = true;
        g_frameMap += " [picture copied]";
    }
    ID3D11Resource* resource = ResourceOf(view);
    char step[64];
    if (!resource)
    {
        snprintf(step, sizeof(step), " none");
    }
    else
    {
        size_t index = 0;
        while (index < g_mapTargets.size() && g_mapTargets[index] != resource)
        {
            ++index;
        }
        if (index == g_mapTargets.size())
        {
            g_mapTargets.push_back(resource);
        }
        D3D11_TEXTURE2D_DESC shape = {};
        D3D11_RESOURCE_DIMENSION dimension = D3D11_RESOURCE_DIMENSION_UNKNOWN;
        resource->GetType(&dimension);
        if (dimension == D3D11_RESOURCE_DIMENSION_TEXTURE2D)
        {
            static_cast<ID3D11Texture2D*>(resource)->GetDesc(&shape);
        }
        if (resource == g_backBuffer)
        {
            snprintf(step, sizeof(step), " SCREEN");
        }
        else
        {
            snprintf(step, sizeof(step), " t%u:%ux%u:f%d", static_cast<unsigned>(index), shape.Width, shape.Height,
                     static_cast<int>(shape.Format));
        }
    }
    g_frameMap += step;
    g_frameMap += g_bound ? "+scene" : (depth ? "+other" : "");
    if (g_copiedThisFrame)
    {
        g_frameMap += "*";
    }
    ++g_mapSteps;
}

bool LandmarkIsRecent()
{
    return g_landmarkSeen && g_frame - g_landmarkFrame <= kLandmarkMemory;
}

bool IsGlowTarget(ID3D11RenderTargetView* view)
{
    ID3D11Resource* resource = ResourceOf(view);
    if (!resource || g_expectedWidth == 0)
    {
        return false;
    }
    D3D11_RESOURCE_DIMENSION dimension = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    resource->GetType(&dimension);
    if (dimension != D3D11_RESOURCE_DIMENSION_TEXTURE2D)
    {
        return false;
    }
    D3D11_TEXTURE2D_DESC shape = {};
    static_cast<ID3D11Texture2D*>(resource)->GetDesc(&shape);
    return shape.Width == g_expectedWidth / kGlowDivisor && shape.Height == g_expectedHeight / kGlowDivisor;
}

void FinishScene(ID3D11DeviceContext* context, ID3D11RenderTargetView* scene)
{
    g_finishedThisFrame = true;
    if (g_sceneFinished)
    {
        g_suspended = true;
        g_sceneFinished(context, scene);
        g_suspended = false;
    }
}

void FinishSceneBeforeGlow(ID3D11DeviceContext* context, ID3D11RenderTargetView* next)
{
    if (g_finishedThisFrame || !g_bound || !IsGlowTarget(next))
    {
        return;
    }
    ID3D11RenderTargetView* scene = nullptr;
    context->OMGetRenderTargets(1, &scene, nullptr);
    if (scene && ResourceOf(scene) == g_backBuffer)
    {
        TakeSnapshot(context, g_bound);
        g_landmarkSeen = true;
        g_landmarkFrame = g_frame;
        MeasurePicture(context, PictureMoment::BeforeFog);
        FinishScene(context, scene);
        MeasurePicture(context, PictureMoment::AfterFog);
        RepeatSceneCopy(context);
        AwaitInterface(context, scene);
    }
    SafeRelease(scene);
}

void LogFrameMap(const char* label)
{
    VF_LOG_INFO("mop: %s, %u target changes, + depth bound, * after the depth copy", label, g_mapSteps);
    constexpr size_t kLine = 700;
    for (size_t start = 0; start < g_frameMap.size(); start += kLine)
    {
        VF_LOG_INFO("mop:  %s", g_frameMap.substr(start, kLine).c_str());
    }
}

void TallyLandmark()
{
    if (g_boundary < kWorldBoundaries)
    {
        return;
    }
    ++g_worldFrames;
    const bool found = GlowStepFollows();
    if (found)
    {
        ++g_landmarkFrames;
        if (!g_reportedMap)
        {
            g_reportedMap = true;
            LogFrameMap("world frame with the glow step");
        }
    }
    else if (g_reportedMap && g_missedMaps < kMissedMapLimit)
    {
        ++g_missedMaps;
        LogFrameMap("world frame WITHOUT the glow step");
    }
    if (g_worldFrames >= kTallyFrames)
    {
        VF_LOG_INFO("mop: the glow step was found in %u of the last %u world frames", g_landmarkFrames, g_worldFrames);
        const SceneCopyTally tally = TakeSceneCopyTally();
        VF_LOG_INFO("mop:   the fog reached the glow's copy in %u, by the texture it reads in %u, not at all in %u; that "
                    "texture changed %u time(s)",
                    tally.repeated, tally.repaired, tally.missed, tally.moved);
        g_worldFrames = 0;
        g_landmarkFrames = 0;
    }
}

void ReadProbe(ID3D11DeviceContext* context)
{
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    const HRESULT hr = context->Map(g_probeStaging, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING)
    {
        return;
    }
    g_probe = ProbeState::Idle;
    if (FAILED(hr))
    {
        return;
    }

    float coverage[kMaxBoundaries] = {};
    float most = 0.0f;
    for (unsigned record = 0; record < g_probeRecorded; ++record)
    {
        coverage[record] = CoverageOf(mapped, record);
        most = coverage[record] > most ? coverage[record] : most;
    }
    g_chosen = kNoBoundary;
    unsigned chosenRecord = 0;
    if (most >= kLeastCoverage)
    {
        for (unsigned record = 0; record < g_probeRecorded; ++record)
        {
            if (coverage[record] >= most * kKeptCoverage)
            {
                const bool present = g_probeAtPresent && record + 1 == g_probeRecorded;
                g_chosen = present ? kAtPresent : static_cast<int>(record);
                chosenRecord = record;
            }
        }
        MeasureGround(mapped, chosenRecord);
    }
    context->Unmap(g_probeStaging, 0);
    ReportProbe(coverage);
}

void STDMETHODCALLTYPE SetRenderTargetsWrapper(ID3D11DeviceContext* context, UINT count,
                                               ID3D11RenderTargetView* const* targets, ID3D11DepthStencilView* depth)
{
    if (!g_suspended)
    {
        EndEffectDraws(context);
        EndWaterDraws(context);
    }
    if (g_suspended || !g_allowed)
    {
        g_realSetRenderTargets(context, count, targets, depth);
        return;
    }

    ID3D11RenderTargetView* first = count > 0 && targets ? targets[0] : nullptr;
    RepairSceneCopy(context);
    FinishSceneBeforeGlow(context, first);

    if (g_bound)
    {
        if (g_probe == ProbeState::Recording)
        {
            SampleDepthRange(context);
            RecordProbe(context, g_bound);
        }
        const int boundary = static_cast<int>(g_boundary);
        if (!LandmarkIsRecent() && g_chosen >= 0 && (boundary == g_chosen || boundary == g_chosen - 1))
        {
            TakeSnapshot(context, g_bound);
        }
        ++g_boundary;
        SafeRelease(g_bound);
    }

    g_bound = SceneTextureOf(depth);
    if (g_bound && g_bound != g_lastScene)
    {
        SafeRelease(g_lastScene);
        g_lastScene = g_bound;
        g_lastScene->AddRef();
    }
    g_realSetRenderTargets(context, count, targets, depth);
    KeepAwaitingInterface(context);

    MapFrameStep(first, depth);
    if (!LandmarkIsRecent() && !g_finishedThisFrame && first && g_copiedThisFrame &&
        ResourceOf(first) == g_backBuffer)
    {
        FinishScene(context, first);
    }
}
}

DXGI_FORMAT ShaderFormatFor(DXGI_FORMAT typeless)
{
    switch (typeless)
    {
    case DXGI_FORMAT_R16_TYPELESS: return DXGI_FORMAT_R16_UNORM;
    case DXGI_FORMAT_R24G8_TYPELESS: return DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
    case DXGI_FORMAT_R32_TYPELESS: return DXGI_FORMAT_R32_FLOAT;
    case DXGI_FORMAT_R32G8X24_TYPELESS: return DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
    default: return DXGI_FORMAT_UNKNOWN;
    }
}

ID3D11Texture2D* SceneTextureOf(ID3D11DepthStencilView* view)
{
    if (!view)
    {
        return nullptr;
    }
    ID3D11Resource* resource = nullptr;
    view->GetResource(&resource);
    if (!resource)
    {
        return nullptr;
    }
    ID3D11Texture2D* texture = nullptr;
    resource->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&texture));
    resource->Release();
    if (!texture)
    {
        return nullptr;
    }
    D3D11_TEXTURE2D_DESC shape = {};
    texture->GetDesc(&shape);
    if (shape.Width != g_expectedWidth || shape.Height != g_expectedHeight)
    {
        texture->Release();
        return nullptr;
    }
    return texture;
}

void InstallDepthSelection(ID3D11DeviceContext* context)
{
    if (!context || g_realSetRenderTargets)
    {
        return;
    }
    void* targets =
        HookVtableSlot(context, kOMSetRenderTargetsSlot, reinterpret_cast<void*>(&SetRenderTargetsWrapper));
    if (!targets)
    {
        VF_LOG_ERROR("mop: OMSetRenderTargets could not be hooked for depth selection");
        return;
    }
    g_realSetRenderTargets = reinterpret_cast<SetRenderTargetsFn>(targets);
    VF_LOG_INFO("mop: OMSetRenderTargets hooked; scene depth is copied where it is measured to hold the scene");
}

void OnSceneFinished(SceneFinishedFn handler)
{
    g_sceneFinished = handler;
}

void ExpectBackBuffer(IDXGISwapChain* swapChain)
{
    ID3D11Texture2D* buffer = nullptr;
    g_backBuffer = nullptr;
    if (swapChain && SUCCEEDED(swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&buffer))))
    {
        g_backBuffer = buffer;
        buffer->Release();
    }
    ExpectSceneCopySource(g_backBuffer);
}

bool SceneDepthIsClearedEarly()
{
    return g_chosen >= 0 || LandmarkIsRecent();
}

bool GlowStepFollows()
{
    return g_landmarkSeen && g_landmarkFrame == g_frame;
}

bool GlowStepIsUsual()
{
    return g_landmarkSeen && g_frame - g_landmarkFrame <= 1;
}

bool FinishSceneEarly(ID3D11DeviceContext* context)
{
    if (g_suspended || !g_allowed || g_finishedThisFrame || !g_bound || !g_sceneFinished)
    {
        return false;
    }
    ID3D11RenderTargetView* scene = nullptr;
    context->OMGetRenderTargets(1, &scene, nullptr);
    const bool onScreen = scene && ResourceOf(scene) == g_backBuffer;
    if (onScreen)
    {
        TakeSnapshot(context, g_bound);
        SuspendDepthSelection(true);
        g_sceneFinished(context, scene);
        SuspendDepthSelection(false);
    }
    SafeRelease(scene);
    return onScreen;
}

void AllowDepthSnapshot(bool allowed)
{
    g_allowed = allowed;
}

void ExpectSnapshotSize(unsigned width, unsigned height)
{
    g_expectedWidth = width;
    g_expectedHeight = height;
}

void SuspendDepthSelection(bool suspended)
{
    g_suspended = suspended;
    SuspendSceneCopy(suspended);
}

bool DepthSelectionSuspended()
{
    return g_suspended;
}

void FinishDepthFrame(ID3D11DeviceContext* context)
{
    if (!context || !g_allowed || !g_realSetRenderTargets)
    {
        return;
    }
    FinishInterfaceFrame(context);

    if (g_lastScene)
    {
        if (g_probe == ProbeState::Recording)
        {
            g_probeAtPresent = g_probeRecorded < kMaxBoundaries;
            RecordProbe(context, g_lastScene);
        }
        if (!LandmarkIsRecent() && g_chosen == kAtPresent)
        {
            TakeSnapshot(context, g_lastScene);
        }
    }

    if (g_probe == ProbeState::Recording)
    {
        ChooseWorldRange();
        const FrameInputs* inputs = InputsForSceneDepth();
        g_probeInputs = inputs ? *inputs : FrameInputs();
        g_probeBoundaries = g_boundary;
        g_probe = g_probeRecorded > 0 ? ProbeState::Waiting : ProbeState::Idle;
    }
    else if (g_probe == ProbeState::Waiting && g_frame - g_probeFrame >= kReadbackDelay)
    {
        ReadProbe(context);
    }

    TallyLandmark();
    g_frameMap.clear();
    g_mapTargets.clear();
    g_mapSteps = 0;
    g_mapCopySeen = false;

    const unsigned finishedBoundaries = g_boundary;
    ++g_frame;
    g_boundary = 0;
    g_copiedThisFrame = false;
    g_finishedThisFrame = false;

    const unsigned sinceProbe = g_frame - g_probeFrame;
    const bool frameChanged = finishedBoundaries != g_probeBoundaries && sinceProbe >= kProbeCooldown;
    if (g_probe == ProbeState::Idle && (sinceProbe >= kProbeInterval || frameChanged))
    {
        g_probe = ProbeState::Recording;
        g_probeFrame = g_frame;
        g_probeRecorded = 0;
        g_probeAtPresent = false;
        g_rangeCount = 0;
    }

    void* original = reinterpret_cast<void*>(g_realSetRenderTargets);
    if (RenewVtableSlot(context, kOMSetRenderTargetsSlot, reinterpret_cast<void*>(&SetRenderTargetsWrapper),
                        original))
    {
        g_realSetRenderTargets = reinterpret_cast<SetRenderTargetsFn>(original);
        ++g_hookRenewals;
    }
}

const SceneDepthChoice* ChooseSceneDepth(unsigned width, unsigned height)
{
    if (!g_allowed || (g_chosen == kNoBoundary && !LandmarkIsRecent()) || !g_snapshotFilled || !g_snapshotView ||
        g_snapshotShape.Width != width || g_snapshotShape.Height != height)
    {
        return nullptr;
    }
    g_choice.view = g_snapshotView;
    g_choice.width = g_snapshotShape.Width;
    g_choice.height = g_snapshotShape.Height;
    g_choice.sampleCount = g_snapshotShape.SampleDesc.Count;
    g_choice.fromSnapshot = true;
    return &g_choice;
}

void SampleDepthRange(ID3D11DeviceContext* context)
{
    if (g_suspended || !g_bound || g_probe != ProbeState::Recording)
    {
        return;
    }
    UINT count = 1;
    D3D11_VIEWPORT viewport = {};
    context->RSGetViewports(&count, &viewport);
    if (count == 0 || viewport.Width != static_cast<float>(g_expectedWidth) ||
        viewport.Height != static_cast<float>(g_expectedHeight))
    {
        return;
    }
    const DepthRange range = {viewport.MinDepth, viewport.MaxDepth};
    for (unsigned index = 0; index < g_rangeCount; ++index)
    {
        if (SameRange(g_ranges[index].range, range))
        {
            ++g_ranges[index].count;
            return;
        }
    }
    if (g_rangeCount < kMaxDepthRanges)
    {
        g_ranges[g_rangeCount].range = range;
        g_ranges[g_rangeCount].count = 1;
        ++g_rangeCount;
    }
}

DepthRange WorldDepthRange()
{
    return g_worldRange;
}

void ReleaseDepthSelection()
{
    ReleaseSceneCopy();
    ForgetInterface();
    SafeRelease(g_bound);
    SafeRelease(g_lastScene);
    SafeRelease(g_snapshotView);
    SafeRelease(g_snapshot);
    SafeRelease(g_probeStaging);
    SafeRelease(g_probeScratch);
    g_snapshotFilled = false;
    g_chosen = kNoBoundary;
    g_probe = ProbeState::Idle;
    g_probeRecorded = 0;
    g_boundary = 0;
    g_landmarkSeen = false;
}
}
