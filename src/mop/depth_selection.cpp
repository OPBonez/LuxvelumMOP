#include "depth_selection.h"

#include "vtable_hook.h"
#include "depth_view_pass.h"
#include "../log.h"

#include <map>
#include <cstring>

namespace mop
{
namespace
{
constexpr size_t kDrawIndexedSlot = 12;
constexpr size_t kDrawSlot = 13;
constexpr size_t kOMSetRenderTargetsSlot = 33;
constexpr size_t kClearDepthStencilViewSlot = 53;
constexpr size_t kDrawIndexedInstancedSlot = 20;
constexpr size_t kDrawInstancedSlot = 21;
constexpr size_t kDrawAutoSlot = 38;
constexpr size_t kDrawIndexedInstancedIndirectSlot = 39;
constexpr size_t kDrawInstancedIndirectSlot = 40;
constexpr size_t kExecuteCommandListSlot = 58;
constexpr unsigned kMinimumSceneDraws = 32;

using DrawIndexedFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, INT);
using DrawFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT);
using SetRenderTargetsFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, ID3D11RenderTargetView* const*,
                                                    ID3D11DepthStencilView*);
using ClearDepthFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11DepthStencilView*, UINT, FLOAT, UINT8);
using DrawIndexedInstancedFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, UINT, INT, UINT);
using DrawInstancedFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, UINT, UINT);
using DrawAutoFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*);
using DrawIndirectFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Buffer*, UINT);
using ExecuteCommandListFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11CommandList*, BOOL);

DrawIndexedFn g_realDrawIndexed = nullptr;
DrawFn g_realDraw = nullptr;
SetRenderTargetsFn g_realSetRenderTargets = nullptr;
ClearDepthFn g_realClearDepth = nullptr;
DrawIndexedInstancedFn g_realDrawIndexedInstanced = nullptr;
DrawInstancedFn g_realDrawInstanced = nullptr;
DrawAutoFn g_realDrawAuto = nullptr;
DrawIndirectFn g_realDrawIndexedInstancedIndirect = nullptr;
DrawIndirectFn g_realDrawInstancedIndirect = nullptr;
ExecuteCommandListFn g_realExecuteCommandList = nullptr;

struct DepthUse
{
    unsigned draws = 0;
    unsigned lastFrameDraws = 0;
    unsigned peakDraws = 0;
    unsigned width = 0;
    unsigned height = 0;
    unsigned sampleCount = 0;
    void* texture = nullptr;
    bool measured = false;
};

struct CallCounts
{
    unsigned long long drawIndexed = 0;
    unsigned long long draw = 0;
    unsigned long long setTargets = 0;
    unsigned long long clearDepth = 0;
    unsigned long long drawsWithoutDepth = 0;
    unsigned long long drawIndexedInstanced = 0;
    unsigned long long drawInstanced = 0;
    unsigned long long drawAuto = 0;
    unsigned long long drawIndirect = 0;
    unsigned long long commandLists = 0;
};

CallCounts g_calls;
unsigned g_frames = 0;
ID3D11DeviceContext* g_hookedContext = nullptr;
constexpr unsigned kCensusFrames = 300;

CRITICAL_SECTION g_lock;
bool g_lockReady = false;
std::map<ID3D11DepthStencilView*, DepthUse> g_use;
ID3D11DepthStencilView* g_current = nullptr;
ID3D11DepthStencilView* g_busiest = nullptr;
unsigned g_busiestDraws = 0;

ID3D11Texture2D* g_snapshot = nullptr;
ID3D11ShaderResourceView* g_snapshotView = nullptr;
unsigned g_snapshotWidth = 0;
unsigned g_snapshotHeight = 0;
bool g_snapshotAllowed = true;
bool g_snapshotTaken = false;
unsigned g_clearsOnBusiest = 0;
SceneDepthChoice g_choice;
bool g_reported = false;

const char* ModuleNameFor(void* address)
{
    static char name[MAX_PATH];
    HMODULE module = nullptr;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCSTR>(address), &module) ||
        !GetModuleFileNameA(module, name, MAX_PATH))
    {
        return "unknown";
    }
    const char* slash = strrchr(name, '\\');
    return slash ? slash + 1 : name;
}

void ReportHookSlot(ID3D11DeviceContext* context, size_t slot, void* ours, const char* label)
{
    void** table = *reinterpret_cast<void***>(context);
    void* live = table[slot];
    VF_LOG_INFO("mop:   slot %zu (%s) holds %p in %s, ours is %p%s", slot, label, live, ModuleNameFor(live), ours,
                live == ours ? "" : " -- OVERWRITTEN");
}

void EnsureLock()
{
    if (!g_lockReady)
    {
        InitializeCriticalSection(&g_lock);
        g_lockReady = true;
    }
}

template <typename T>
void SafeRelease(T*& object)
{
    if (object)
    {
        object->Release();
        object = nullptr;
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

ID3D11Texture2D* TextureOf(ID3D11DepthStencilView* view)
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
    return texture;
}

bool EnsureSnapshot(ID3D11Device* device, const D3D11_TEXTURE2D_DESC& source)
{
    if (g_snapshot && g_snapshotWidth == source.Width && g_snapshotHeight == source.Height)
    {
        return true;
    }

    SafeRelease(g_snapshotView);
    SafeRelease(g_snapshot);

    D3D11_TEXTURE2D_DESC copy = source;
    copy.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    copy.Usage = D3D11_USAGE_DEFAULT;
    copy.CPUAccessFlags = 0;
    copy.MiscFlags = 0;
    if (FAILED(device->CreateTexture2D(&copy, nullptr, &g_snapshot)))
    {
        return false;
    }

    D3D11_SHADER_RESOURCE_VIEW_DESC description = {};
    description.Format = ShaderFormatFor(source.Format);
    if (description.Format == DXGI_FORMAT_UNKNOWN)
    {
        SafeRelease(g_snapshot);
        return false;
    }
    if (source.SampleDesc.Count > 1)
    {
        description.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
    }
    else
    {
        description.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        description.Texture2D.MipLevels = 1;
    }

    if (FAILED(device->CreateShaderResourceView(g_snapshot, &description, &g_snapshotView)))
    {
        SafeRelease(g_snapshot);
        return false;
    }

    g_snapshotWidth = source.Width;
    g_snapshotHeight = source.Height;
    VF_LOG_INFO("mop: keeping a copy of the scene depth, %ux%u", g_snapshotWidth, g_snapshotHeight);
    return true;
}

void TakeSnapshot(ID3D11DeviceContext* context, ID3D11DepthStencilView* view)
{
    ID3D11Texture2D* texture = TextureOf(view);
    if (!texture)
    {
        return;
    }

    D3D11_TEXTURE2D_DESC source = {};
    texture->GetDesc(&source);

    ID3D11Device* device = nullptr;
    context->GetDevice(&device);
    if (device)
    {
        if (EnsureSnapshot(device, source))
        {
            context->CopyResource(g_snapshot, texture);
            g_snapshotTaken = true;
        }
        device->Release();
    }
    texture->Release();
}

void CountDraw(ID3D11DeviceContext* context)
{
    if (!g_current)
    {
        ++g_calls.drawsWithoutDepth;
        return;
    }
    EnsureLock();
    EnterCriticalSection(&g_lock);
    g_use[g_current].draws += 1;
    LeaveCriticalSection(&g_lock);
}

void STDMETHODCALLTYPE DrawIndexedWrapper(ID3D11DeviceContext* context, UINT indexCount, UINT startIndex,
                                          INT baseVertex)
{
    ++g_calls.drawIndexed;
    CountDraw(context);
    g_realDrawIndexed(context, indexCount, startIndex, baseVertex);
}

void STDMETHODCALLTYPE DrawWrapper(ID3D11DeviceContext* context, UINT vertexCount, UINT startVertex)
{
    ++g_calls.draw;
    CountDraw(context);
    g_realDraw(context, vertexCount, startVertex);
}

void STDMETHODCALLTYPE DrawIndexedInstancedWrapper(ID3D11DeviceContext* context, UINT indexCountPerInstance,
                                                   UINT instanceCount, UINT startIndex, INT baseVertex,
                                                   UINT startInstance)
{
    ++g_calls.drawIndexedInstanced;
    CountDraw(context);
    g_realDrawIndexedInstanced(context, indexCountPerInstance, instanceCount, startIndex, baseVertex, startInstance);
}

void STDMETHODCALLTYPE DrawInstancedWrapper(ID3D11DeviceContext* context, UINT vertexCountPerInstance,
                                            UINT instanceCount, UINT startVertex, UINT startInstance)
{
    ++g_calls.drawInstanced;
    CountDraw(context);
    g_realDrawInstanced(context, vertexCountPerInstance, instanceCount, startVertex, startInstance);
}

void STDMETHODCALLTYPE DrawAutoWrapper(ID3D11DeviceContext* context)
{
    ++g_calls.drawAuto;
    CountDraw(context);
    g_realDrawAuto(context);
}

void STDMETHODCALLTYPE DrawIndexedInstancedIndirectWrapper(ID3D11DeviceContext* context, ID3D11Buffer* arguments,
                                                           UINT offset)
{
    ++g_calls.drawIndirect;
    CountDraw(context);
    g_realDrawIndexedInstancedIndirect(context, arguments, offset);
}

void STDMETHODCALLTYPE DrawInstancedIndirectWrapper(ID3D11DeviceContext* context, ID3D11Buffer* arguments,
                                                    UINT offset)
{
    ++g_calls.drawIndirect;
    CountDraw(context);
    g_realDrawInstancedIndirect(context, arguments, offset);
}

void STDMETHODCALLTYPE ExecuteCommandListWrapper(ID3D11DeviceContext* context, ID3D11CommandList* list,
                                                 BOOL restoreState)
{
    ++g_calls.commandLists;
    g_realExecuteCommandList(context, list, restoreState);
}

void STDMETHODCALLTYPE SetRenderTargetsWrapper(ID3D11DeviceContext* context, UINT count,
                                               ID3D11RenderTargetView* const* targets, ID3D11DepthStencilView* depth)
{
    ++g_calls.setTargets;
    if (depth)
    {
        EnsureLock();
        EnterCriticalSection(&g_lock);
        DepthUse& use = g_use[depth];
        const bool measured = use.measured;
        LeaveCriticalSection(&g_lock);
        if (!measured)
        {
            ID3D11Texture2D* texture = TextureOf(depth);
            D3D11_TEXTURE2D_DESC description = {};
            if (texture)
            {
                texture->GetDesc(&description);
                texture->Release();
            }
            EnterCriticalSection(&g_lock);
            DepthUse& fill = g_use[depth];
            fill.measured = true;
            fill.texture = texture;
            fill.width = description.Width;
            fill.height = description.Height;
            fill.sampleCount = description.SampleDesc.Count;
            LeaveCriticalSection(&g_lock);
        }
    }
    if (g_snapshotAllowed && g_current && g_current == g_busiest && g_current != depth)
    {
        EnsureLock();
        EnterCriticalSection(&g_lock);
        const unsigned draws = g_use[g_current].draws;
        LeaveCriticalSection(&g_lock);
        if (draws >= kMinimumSceneDraws && !g_snapshotTaken)
        {
            TakeSnapshot(context, g_current);
        }
    }
    g_current = depth;
    g_realSetRenderTargets(context, count, targets, depth);
}

void STDMETHODCALLTYPE ClearDepthWrapper(ID3D11DeviceContext* context, ID3D11DepthStencilView* view, UINT flags,
                                         FLOAT depth, UINT8 stencil)
{
    ++g_calls.clearDepth;
    if (g_snapshotAllowed && view && view == g_busiest && !g_snapshotTaken)
    {
        EnsureLock();
        EnterCriticalSection(&g_lock);
        const unsigned draws = g_use[view].draws;
        LeaveCriticalSection(&g_lock);
        if (draws >= kMinimumSceneDraws)
        {
            ++g_clearsOnBusiest;
            TakeSnapshot(context, view);
        }
    }
    g_realClearDepth(context, view, flags, depth, stencil);
}
}

void ReportHookSlots(ID3D11DeviceContext* context)
{
    if (!context)
    {
        return;
    }
    ReportHookSlot(context, kDrawIndexedSlot, reinterpret_cast<void*>(&DrawIndexedWrapper), "DrawIndexed");
    ReportHookSlot(context, kDrawSlot, reinterpret_cast<void*>(&DrawWrapper), "Draw");
    ReportHookSlot(context, kDrawIndexedInstancedSlot, reinterpret_cast<void*>(&DrawIndexedInstancedWrapper),
                   "DrawIndexedInstanced");
    ReportHookSlot(context, kOMSetRenderTargetsSlot, reinterpret_cast<void*>(&SetRenderTargetsWrapper),
                   "OMSetRenderTargets");
    ReportHookSlot(context, kClearDepthStencilViewSlot, reinterpret_cast<void*>(&ClearDepthWrapper),
                   "ClearDepthStencilView");
}

void InstallDepthSelection(ID3D11DeviceContext* context)
{
    if (!context || g_realDraw)
    {
        return;
    }

    void* drawIndexed = HookVtableSlot(context, kDrawIndexedSlot, reinterpret_cast<void*>(&DrawIndexedWrapper));
    void* draw = HookVtableSlot(context, kDrawSlot, reinterpret_cast<void*>(&DrawWrapper));
    void* targets = HookVtableSlot(context, kOMSetRenderTargetsSlot,
                                   reinterpret_cast<void*>(&SetRenderTargetsWrapper));
    void* clear = HookVtableSlot(context, kClearDepthStencilViewSlot, reinterpret_cast<void*>(&ClearDepthWrapper));

    if (!drawIndexed || !draw || !targets || !clear)
    {
        VF_LOG_ERROR("mop: the device context could not be hooked for depth selection");
        return;
    }

    g_realDrawIndexed = reinterpret_cast<DrawIndexedFn>(drawIndexed);
    g_realDraw = reinterpret_cast<DrawFn>(draw);
    g_realSetRenderTargets = reinterpret_cast<SetRenderTargetsFn>(targets);
    g_realClearDepth = reinterpret_cast<ClearDepthFn>(clear);

    g_realDrawIndexedInstanced = reinterpret_cast<DrawIndexedInstancedFn>(
        HookVtableSlot(context, kDrawIndexedInstancedSlot, reinterpret_cast<void*>(&DrawIndexedInstancedWrapper)));
    g_realDrawInstanced = reinterpret_cast<DrawInstancedFn>(
        HookVtableSlot(context, kDrawInstancedSlot, reinterpret_cast<void*>(&DrawInstancedWrapper)));
    g_realDrawAuto = reinterpret_cast<DrawAutoFn>(
        HookVtableSlot(context, kDrawAutoSlot, reinterpret_cast<void*>(&DrawAutoWrapper)));
    g_realDrawIndexedInstancedIndirect = reinterpret_cast<DrawIndirectFn>(HookVtableSlot(
        context, kDrawIndexedInstancedIndirectSlot, reinterpret_cast<void*>(&DrawIndexedInstancedIndirectWrapper)));
    g_realDrawInstancedIndirect = reinterpret_cast<DrawIndirectFn>(
        HookVtableSlot(context, kDrawInstancedIndirectSlot, reinterpret_cast<void*>(&DrawInstancedIndirectWrapper)));
    g_realExecuteCommandList = reinterpret_cast<ExecuteCommandListFn>(
        HookVtableSlot(context, kExecuteCommandListSlot, reinterpret_cast<void*>(&ExecuteCommandListWrapper)));

    g_hookedContext = context;
    VF_LOG_INFO("mop: every draw entry point, render targets and depth clears hooked on context %p",
                static_cast<void*>(context));
}

void AllowDepthSnapshot(bool allowed)
{
    g_snapshotAllowed = allowed;
}

const SceneDepthChoice* ChooseSceneDepth(ID3D11Device* device, unsigned width, unsigned height)
{
    if (!device || !g_busiest)
    {
        return nullptr;
    }

    ID3D11Texture2D* texture = TextureOf(g_busiest);
    if (!texture)
    {
        return nullptr;
    }

    D3D11_TEXTURE2D_DESC description = {};
    texture->GetDesc(&description);

    g_choice.texture = texture;
    g_choice.width = description.Width;
    g_choice.height = description.Height;
    g_choice.sampleCount = description.SampleDesc.Count;
    g_choice.drawCount = g_busiestDraws;

    if (g_snapshotTaken && g_snapshotView && g_snapshotWidth == description.Width &&
        g_snapshotHeight == description.Height)
    {
        g_choice.view = g_snapshotView;
        g_choice.fromSnapshot = true;
        texture->Release();
        return &g_choice;
    }

    static ID3D11ShaderResourceView* liveView = nullptr;
    static ID3D11Texture2D* liveTexture = nullptr;
    if (liveTexture != texture)
    {
        SafeRelease(liveView);
        D3D11_SHADER_RESOURCE_VIEW_DESC view = {};
        view.Format = ShaderFormatFor(description.Format);
        if (view.Format == DXGI_FORMAT_UNKNOWN)
        {
            texture->Release();
            return nullptr;
        }
        if (description.SampleDesc.Count > 1)
        {
            view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
        }
        else
        {
            view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            view.Texture2D.MipLevels = 1;
        }
        if (FAILED(device->CreateShaderResourceView(texture, &view, &liveView)))
        {
            texture->Release();
            return nullptr;
        }
        liveTexture = texture;
    }

    g_choice.view = liveView;
    g_choice.fromSnapshot = false;
    texture->Release();
    return &g_choice;
}

void EndDepthSelectionFrame()
{
    EnsureLock();
    EnterCriticalSection(&g_lock);

    ID3D11DepthStencilView* busiest = nullptr;
    unsigned most = 0;
    for (auto& entry : g_use)
    {
        entry.second.lastFrameDraws = entry.second.draws;
        if (entry.second.draws > entry.second.peakDraws)
        {
            entry.second.peakDraws = entry.second.draws;
        }
        if (entry.second.draws > most)
        {
            most = entry.second.draws;
            busiest = entry.first;
        }
        entry.second.draws = 0;
    }

    if (busiest && most >= kMinimumSceneDraws)
    {
        g_busiest = busiest;
        g_busiestDraws = most;
    }

    ++g_frames;
    const bool census = (g_frames % kCensusFrames) == 0;
    if (census)
    {
        VF_LOG_INFO("mop: after %u frames: DrawIndexed %llu, Draw %llu, DrawIndexedInstanced %llu, "
                    "DrawInstanced %llu, DrawAuto %llu, indirect %llu, command lists %llu",
                    g_frames, g_calls.drawIndexed, g_calls.draw, g_calls.drawIndexedInstanced,
                    g_calls.drawInstanced, g_calls.drawAuto, g_calls.drawIndirect, g_calls.commandLists);
        VF_LOG_INFO("mop:   OMSetRenderTargets %llu, ClearDepthStencilView %llu, draws with no depth bound %llu",
                    g_calls.setTargets, g_calls.clearDepth, g_calls.drawsWithoutDepth);
        ReportDepthViewTally();
        ReportHookSlots(g_hookedContext);
        if (g_use.empty())
        {
            VF_LOG_INFO("mop:   no depth-stencil view was ever bound");
        }
        for (const auto& entry : g_use)
        {
            VF_LOG_INFO("mop:   view %p texture %p %ux%u %u sample(s), peak %u draw(s) in a frame%s",
                        static_cast<void*>(entry.first), entry.second.texture, entry.second.width,
                        entry.second.height, entry.second.sampleCount, entry.second.peakDraws,
                        entry.first == g_busiest ? ", chosen" : "");
        }
    }

    LeaveCriticalSection(&g_lock);
    g_snapshotTaken = false;
    g_current = nullptr;
}

void ReleaseDepthSelection()
{
    SafeRelease(g_snapshotView);
    SafeRelease(g_snapshot);
    g_snapshotWidth = 0;
    g_snapshotHeight = 0;
    EnsureLock();
    EnterCriticalSection(&g_lock);
    g_use.clear();
    g_busiest = nullptr;
    g_busiestDraws = 0;
    LeaveCriticalSection(&g_lock);
}

void ReportDepthSelection()
{
    if (g_reported || !g_busiest)
    {
        return;
    }
    g_reported = true;
    VF_LOG_INFO("mop: the busiest depth buffer took %u draw(s), %ux%u, copied %s, %u clear(s) came before Present",
                g_busiestDraws, g_choice.width, g_choice.height, g_choice.fromSnapshot ? "yes" : "no",
                g_clearsOnBusiest);
}
}
