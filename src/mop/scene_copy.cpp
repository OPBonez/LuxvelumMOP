#include "scene_copy.h"

#include "vtable_hook.h"
#include "../log.h"

namespace mop
{
namespace
{
constexpr size_t kCopySubresourceRegionSlot = 46;
constexpr size_t kCopyResourceSlot = 47;
constexpr unsigned kMoments = 3;
constexpr unsigned kReadbackDelay = 3;
constexpr ULONGLONG kMeasureSpacingMs = 5000;
constexpr float kMeasuredHeight = 0.45f;

using CopyRegionFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Resource*, UINT, UINT, UINT, UINT,
                                              ID3D11Resource*, UINT, const D3D11_BOX*);
using CopyResourceFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Resource*, ID3D11Resource*);

struct RecordedCopy
{
    ID3D11Resource* destination = nullptr;
    bool whole = true;
    bool boxed = false;
    UINT destinationPart = 0;
    UINT x = 0;
    UINT y = 0;
    UINT z = 0;
    UINT sourcePart = 0;
    D3D11_BOX box = {};
};

CopyRegionFn g_realCopyRegion = nullptr;
CopyResourceFn g_realCopyResource = nullptr;
ID3D11Resource* g_backBuffer = nullptr;
bool g_suspended = false;
RecordedCopy g_copy;
ID3D11Resource* g_glowSource = nullptr;
bool g_filledEarly = false;
bool g_awaitingRepair = false;
bool g_reportedCopy = false;
bool g_reportedRepair = false;
SceneCopyTally g_tally;

ID3D11Texture2D* g_staging = nullptr;
D3D11_TEXTURE2D_DESC g_pictureShape = {};
unsigned g_recordedMoments = 0;
unsigned g_framesSinceMeasure = 0;
bool g_measuring = false;
bool g_waiting = false;
ULONGLONG g_nextMeasure = 0;

template <typename T>
void SafeRelease(T*& object)
{
    if (object)
    {
        object->Release();
        object = nullptr;
    }
}

bool TextureShape(ID3D11Resource* resource, D3D11_TEXTURE2D_DESC& shape)
{
    D3D11_RESOURCE_DIMENSION dimension = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    resource->GetType(&dimension);
    if (dimension != D3D11_RESOURCE_DIMENSION_TEXTURE2D)
    {
        return false;
    }
    static_cast<ID3D11Texture2D*>(resource)->GetDesc(&shape);
    return true;
}

void ForgetCopy()
{
    SafeRelease(g_copy.destination);
    g_copy = RecordedCopy();
}

void Record(ID3D11Resource* destination)
{
    ForgetCopy();
    g_copy.destination = destination;
    destination->AddRef();
}

bool FromBackBuffer(ID3D11Resource* destination, ID3D11Resource* source)
{
    return !g_suspended && destination && source && source == g_backBuffer;
}

void STDMETHODCALLTYPE CopyRegionWrapper(ID3D11DeviceContext* context, ID3D11Resource* destination,
                                         UINT destinationPart, UINT x, UINT y, UINT z, ID3D11Resource* source,
                                         UINT sourcePart, const D3D11_BOX* box)
{
    g_realCopyRegion(context, destination, destinationPart, x, y, z, source, sourcePart, box);
    if (FromBackBuffer(destination, source))
    {
        Record(destination);
        g_copy.whole = false;
        g_copy.destinationPart = destinationPart;
        g_copy.x = x;
        g_copy.y = y;
        g_copy.z = z;
        g_copy.sourcePart = sourcePart;
        g_copy.boxed = box != nullptr;
        if (box)
        {
            g_copy.box = *box;
        }
    }
}

void STDMETHODCALLTYPE CopyResourceWrapper(ID3D11DeviceContext* context, ID3D11Resource* destination,
                                           ID3D11Resource* source)
{
    g_realCopyResource(context, destination, source);
    if (FromBackBuffer(destination, source))
    {
        Record(destination);
    }
}

bool SameColourFamily(DXGI_FORMAT format)
{
    return format == DXGI_FORMAT_R8G8B8A8_TYPELESS || format == DXGI_FORMAT_R8G8B8A8_UNORM ||
           format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
}

bool Matches(ID3D11Resource* candidate, const D3D11_TEXTURE2D_DESC& picture)
{
    D3D11_TEXTURE2D_DESC shape = {};
    return candidate && candidate != g_backBuffer && TextureShape(candidate, shape) && shape.Width == picture.Width &&
           shape.Height == picture.Height && shape.MipLevels == 1 && shape.ArraySize == 1 &&
           shape.SampleDesc.Count == 1 && picture.SampleDesc.Count == 1 && shape.Usage == D3D11_USAGE_DEFAULT &&
           SameColourFamily(shape.Format) && SameColourFamily(picture.Format);
}

bool EnsureStaging()
{
    D3D11_TEXTURE2D_DESC shape = {};
    if (!g_backBuffer || !TextureShape(g_backBuffer, shape) || shape.SampleDesc.Count != 1 ||
        !SameColourFamily(shape.Format))
    {
        return false;
    }
    if (g_staging && shape.Width == g_pictureShape.Width && shape.Height == g_pictureShape.Height)
    {
        return true;
    }
    SafeRelease(g_staging);
    g_pictureShape = shape;
    shape.Width = g_pictureShape.Width / 3;
    shape.Height = kMoments;
    shape.MipLevels = 1;
    shape.ArraySize = 1;
    shape.Usage = D3D11_USAGE_STAGING;
    shape.BindFlags = 0;
    shape.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    shape.MiscFlags = 0;
    ID3D11Device* device = nullptr;
    g_backBuffer->GetDevice(&device);
    device->CreateTexture2D(&shape, nullptr, &g_staging);
    device->Release();
    return g_staging != nullptr;
}

void ReadMeasure(ID3D11DeviceContext* context)
{
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    const HRESULT hr = context->Map(g_staging, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING)
    {
        return;
    }
    g_waiting = false;
    if (FAILED(hr))
    {
        return;
    }
    float mean[kMoments][3] = {};
    const unsigned width = g_pictureShape.Width / 3;
    for (unsigned moment = 0; moment < kMoments; ++moment)
    {
        const auto* row = static_cast<const unsigned char*>(mapped.pData) + static_cast<size_t>(moment) * mapped.RowPitch;
        for (unsigned pixel = 0; pixel < width; ++pixel)
        {
            for (unsigned channel = 0; channel < 3; ++channel)
            {
                mean[moment][channel] += static_cast<float>(row[pixel * 4 + channel]) / static_cast<float>(width);
            }
        }
    }
    context->Unmap(g_staging, 0);
    VF_LOG_INFO("mop: picture, before the fog %.1f %.1f %.1f, after it %.1f %.1f %.1f, at the frame's end %.1f %.1f %.1f",
                mean[0][0], mean[0][1], mean[0][2], mean[1][0], mean[1][1], mean[1][2], mean[2][0], mean[2][1],
                mean[2][2]);
}

void RenewHooks(ID3D11DeviceContext* context)
{
    void* region = reinterpret_cast<void*>(g_realCopyRegion);
    if (RenewVtableSlot(context, kCopySubresourceRegionSlot, reinterpret_cast<void*>(&CopyRegionWrapper), region))
    {
        g_realCopyRegion = reinterpret_cast<CopyRegionFn>(region);
    }
    void* whole = reinterpret_cast<void*>(g_realCopyResource);
    if (RenewVtableSlot(context, kCopyResourceSlot, reinterpret_cast<void*>(&CopyResourceWrapper), whole))
    {
        g_realCopyResource = reinterpret_cast<CopyResourceFn>(whole);
    }
}
}

void InstallSceneCopy(ID3D11DeviceContext* context)
{
    if (!context || g_realCopyRegion || g_realCopyResource)
    {
        return;
    }
    void** vtable = *reinterpret_cast<void***>(context);
    g_realCopyRegion = reinterpret_cast<CopyRegionFn>(vtable[kCopySubresourceRegionSlot]);
    g_realCopyResource = reinterpret_cast<CopyResourceFn>(vtable[kCopyResourceSlot]);
    RenewHooks(context);
    VF_LOG_INFO("mop: CopyResource and CopySubresourceRegion hooked for the glow's copy of the scene");
}

void ExpectSceneCopySource(ID3D11Resource* backBuffer)
{
    g_backBuffer = backBuffer;
}

void SuspendSceneCopy(bool suspended)
{
    g_suspended = suspended;
}

bool SceneCopyHappened()
{
    return g_copy.destination != nullptr;
}

bool RepeatSceneCopy(ID3D11DeviceContext* context)
{
    if (!g_copy.destination || !g_backBuffer)
    {
        D3D11_TEXTURE2D_DESC picture = {};
        g_filledEarly = g_backBuffer && TextureShape(g_backBuffer, picture) && Matches(g_glowSource, picture);
        if (g_filledEarly)
        {
            g_realCopyResource(context, g_glowSource, g_backBuffer);
        }
        g_awaitingRepair = true;
        return g_filledEarly;
    }
    if (g_copy.whole)
    {
        g_realCopyResource(context, g_copy.destination, g_backBuffer);
    }
    else
    {
        g_realCopyRegion(context, g_copy.destination, g_copy.destinationPart, g_copy.x, g_copy.y, g_copy.z,
                         g_backBuffer, g_copy.sourcePart, g_copy.boxed ? &g_copy.box : nullptr);
    }
    ++g_tally.repeated;
    if (!g_reportedCopy)
    {
        g_reportedCopy = true;
        D3D11_TEXTURE2D_DESC shape = {};
        TextureShape(g_copy.destination, shape);
        VF_LOG_INFO("mop: the client copied its picture to a %ux%u texture, format %d, %s; repeated with the fog in it",
                    shape.Width, shape.Height, static_cast<int>(shape.Format), g_copy.whole ? "whole" : "in part");
    }
    return true;
}

void RepairSceneCopy(ID3D11DeviceContext* context)
{
    if (!g_awaitingRepair || !g_backBuffer)
    {
        return;
    }
    g_awaitingRepair = false;
    D3D11_TEXTURE2D_DESC picture = {};
    ID3D11ShaderResourceView* view = nullptr;
    context->PSGetShaderResources(0, 1, &view);
    ID3D11Resource* source = nullptr;
    if (view)
    {
        view->GetResource(&source);
    }
    if (TextureShape(g_backBuffer, picture) && Matches(source, picture))
    {
        if (!g_filledEarly || source != g_glowSource)
        {
            g_realCopyResource(context, source, g_backBuffer);
        }
        if (source != g_glowSource)
        {
            SafeRelease(g_glowSource);
            ++g_tally.moved;
            g_glowSource = source;
            g_glowSource->AddRef();
        }
        ++g_tally.repaired;
        if (!g_reportedRepair)
        {
            g_reportedRepair = true;
            VF_LOG_INFO("mop: no copy was seen, the fogged picture went to the texture the glow step reads");
        }
    }
    else
    {
        ++g_tally.missed;
        if (!g_reportedRepair)
        {
            g_reportedRepair = true;
            D3D11_TEXTURE2D_DESC shape = {};
            const bool texture = source && TextureShape(source, shape);
            VF_LOG_ERROR("mop: no copy was seen and the glow step reads %s, %ux%u, format %d",
                         source == g_backBuffer ? "the back buffer" : (texture ? "another texture" : "nothing known"),
                         shape.Width, shape.Height, static_cast<int>(shape.Format));
        }
    }
    SafeRelease(source);
    SafeRelease(view);
}

void MeasurePicture(ID3D11DeviceContext* context, PictureMoment moment)
{
    const unsigned row = static_cast<unsigned>(moment);
    if (!g_measuring || row != g_recordedMoments || !EnsureStaging())
    {
        return;
    }
    const UINT left = g_pictureShape.Width / 3;
    const UINT line = static_cast<UINT>(static_cast<float>(g_pictureShape.Height) * kMeasuredHeight);
    const D3D11_BOX box = {left, line, 0, left + g_pictureShape.Width / 3, line + 1, 1};
    g_realCopyRegion(context, g_staging, 0, 0, row, 0, g_backBuffer, 0, &box);
    ++g_recordedMoments;
}

void FinishSceneCopyFrame(ID3D11DeviceContext* context)
{
    if (!context || !g_realCopyRegion || !g_realCopyResource)
    {
        return;
    }
    if (g_measuring)
    {
        MeasurePicture(context, PictureMoment::FrameEnd);
        if (g_recordedMoments == kMoments)
        {
            g_measuring = false;
            g_waiting = true;
            g_framesSinceMeasure = 0;
        }
    }
    else if (g_waiting && ++g_framesSinceMeasure >= kReadbackDelay)
    {
        ReadMeasure(context);
    }
    g_recordedMoments = 0;

    const ULONGLONG now = GetTickCount64();
    if (!g_measuring && !g_waiting && now >= g_nextMeasure)
    {
        g_measuring = true;
        g_nextMeasure = now + kMeasureSpacingMs;
    }
    g_awaitingRepair = false;
    ForgetCopy();
    RenewHooks(context);
}

SceneCopyTally TakeSceneCopyTally()
{
    const SceneCopyTally tally = g_tally;
    g_tally = SceneCopyTally();
    return tally;
}

void ReleaseSceneCopy()
{
    ForgetCopy();
    SafeRelease(g_glowSource);
    SafeRelease(g_staging);
    g_backBuffer = nullptr;
    g_measuring = false;
    g_waiting = false;
    g_awaitingRepair = false;
    g_recordedMoments = 0;
}
}
