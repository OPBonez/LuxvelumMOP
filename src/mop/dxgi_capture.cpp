#include "dxgi_capture.h"

#include "constant_scan.h"
#include "depth_access.h"
#include "depth_selection.h"
#include "frame_inputs.h"
#include "light_archive.h"
#include "panel_host.h"
#include "scene_copy.h"
#include "world_fog_pass.h"
#include "world_grid_pass.h"
#include "depth_view_pass.h"
#include "stage_one_pass.h"
#include "vtable_hook.h"
#include "water_depth.h"
#include "grass_sway.h"
#include "water_surface.h"
#include "../log.h"

namespace mop
{
namespace
{
constexpr size_t kCreateSwapChainSlot = 10;
constexpr size_t kPresentSlot = 8;
constexpr size_t kResizeBuffersSlot = 13;

using CreateFactoryFn = HRESULT(WINAPI*)(REFIID, void**);
using CreateSwapChainFn = HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory*, IUnknown*, DXGI_SWAP_CHAIN_DESC*,
                                                      IDXGISwapChain**);
using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using ResizeBuffersFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);

CreateFactoryFn g_realCreateFactory = nullptr;
CreateSwapChainFn g_realCreateSwapChain = nullptr;
PresentFn g_realPresent = nullptr;
ResizeBuffersFn g_realResizeBuffers = nullptr;

RenderTarget g_target;
bool g_swapChainHooked = false;
unsigned g_swapChainCount = 0;

void RecordSwapChain(IDXGISwapChain* swapChain, IUnknown* owner)
{
    DXGI_SWAP_CHAIN_DESC description = {};
    if (FAILED(swapChain->GetDesc(&description)))
    {
        return;
    }

    ID3D11Device* device = nullptr;
    if (owner)
    {
        owner->QueryInterface(__uuidof(ID3D11Device), reinterpret_cast<void**>(&device));
    }
    if (!device)
    {
        swapChain->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&device));
    }

    g_target.swapChain = swapChain;
    g_target.device = device;
    g_target.window = description.OutputWindow;
    g_target.width = description.BufferDesc.Width;
    g_target.height = description.BufferDesc.Height;
    g_target.format = description.BufferDesc.Format;
    g_target.sampleCount = description.SampleDesc.Count;
    ExpectSceneDepthSize(g_target.width, g_target.height);
    ExpectSnapshotSize(g_target.width, g_target.height);

    if (device)
    {
        ID3D11DeviceContext* context = nullptr;
        device->GetImmediateContext(&context);
        g_target.context = context;
        if (context)
        {
            context->Release();
        }
        if (g_target.height > 0)
        {
            const float aspect = static_cast<float>(g_target.width) / static_cast<float>(g_target.height);
            SetConstantScanAspect(aspect);
            ExpectInputAspect(aspect);
        }
        InstallConstantScan(g_target.context);
        InstallDepthSelection(g_target.context);
        InstallSceneCopy(g_target.context);
        InstallWaterSurface(g_target.context);
        InstallGrassSway(g_target.context);
        device->Release();
    }

    ++g_swapChainCount;
    VF_LOG_INFO("mop: swap chain %u is %p on device %p, window %p, %ux%u, format %d, %u sample(s)", g_swapChainCount,
                static_cast<void*>(swapChain), static_cast<void*>(g_target.device),
                static_cast<void*>(g_target.window), g_target.width, g_target.height,
                static_cast<int>(g_target.format), g_target.sampleCount);
}

HRESULT STDMETHODCALLTYPE PresentWrapper(IDXGISwapChain* swapChain, UINT syncInterval, UINT flags)
{
    if (swapChain != g_target.swapChain)
    {
        ReleaseStageOneTargets();
        ReleaseWorldGridTargets();
        ReleaseDepthSelection();
        ReleaseWaterDepth();
        RecordSwapChain(swapChain, nullptr);
    }
    AdvanceConstantScan(g_target.context);
    ReportLightTable();

    FinishDepthFrame(g_target.context);
    FinishSceneCopyFrame(g_target.context);
    EndWaterDraws(g_target.context);
    SuspendDepthSelection(true);
    if (WorldFogEnabled())
    {
        FinishFogFrame(g_target.context, swapChain, g_target.window);
        ExpectBackBuffer(swapChain);
        OnSceneFinished(&DrawWorldFog);
    }
    else if (WorldGridEnabled())
    {
        DrawWorldGrid(g_target);
    }
    else if (!DrawDepthView(g_target))
    {
        DrawStageOnePass(g_target);
    }
    SuspendDepthSelection(false);
    FinishWaterFrame(g_target.context);
    FinishGrassFrame(g_target.context);
    FinishInputFrame();
    SuspendDepthSelection(true);
    FinishPanelFrame(g_target);
    SuspendDepthSelection(false);
    return g_realPresent(swapChain, syncInterval, flags);
}

HRESULT STDMETHODCALLTYPE ResizeBuffersWrapper(IDXGISwapChain* swapChain, UINT bufferCount, UINT width, UINT height,
                                               DXGI_FORMAT format, UINT flags)
{
    if (swapChain == g_target.swapChain)
    {
        ReleaseStageOneTargets();
        ReleaseWorldGridTargets();
        ReleaseDepthViewResources();
        ReleaseDepthSelection();
        ReleaseWaterDepth();
        ForgetDepthSurfaces();
    }

    const HRESULT hr = g_realResizeBuffers(swapChain, bufferCount, width, height, format, flags);

    if (SUCCEEDED(hr) && swapChain == g_target.swapChain)
    {
        DXGI_SWAP_CHAIN_DESC description = {};
        if (SUCCEEDED(swapChain->GetDesc(&description)))
        {
            g_target.width = description.BufferDesc.Width;
            g_target.height = description.BufferDesc.Height;
            g_target.format = description.BufferDesc.Format;
            g_target.sampleCount = description.SampleDesc.Count;
        }
        if (g_target.height > 0)
        {
            const float aspect = static_cast<float>(g_target.width) / static_cast<float>(g_target.height);
            SetConstantScanAspect(aspect);
            ExpectInputAspect(aspect);
        }
        ExpectSceneDepthSize(g_target.width, g_target.height);
        ExpectSnapshotSize(g_target.width, g_target.height);
        VF_LOG_INFO("mop: swap chain resized to %ux%u", g_target.width, g_target.height);
    }
    return hr;
}

void HookSwapChain(IDXGISwapChain* swapChain)
{
    if (g_swapChainHooked)
    {
        return;
    }

    void* present = HookVtableSlot(swapChain, kPresentSlot, reinterpret_cast<void*>(&PresentWrapper));
    void* resize = HookVtableSlot(swapChain, kResizeBuffersSlot, reinterpret_cast<void*>(&ResizeBuffersWrapper));
    if (!present)
    {
        VF_LOG_ERROR("mop: the swap chain's Present could not be hooked");
        return;
    }

    g_realPresent = reinterpret_cast<PresentFn>(present);
    g_realResizeBuffers = reinterpret_cast<ResizeBuffersFn>(resize);
    g_swapChainHooked = true;
    VF_LOG_INFO("mop: Present and ResizeBuffers hooked");
}

HRESULT STDMETHODCALLTYPE CreateSwapChainWrapper(IDXGIFactory* factory, IUnknown* device,
                                                 DXGI_SWAP_CHAIN_DESC* description, IDXGISwapChain** swapChain)
{
    const HRESULT hr = g_realCreateSwapChain(factory, device, description, swapChain);
    if (FAILED(hr) || !swapChain || !*swapChain)
    {
        VF_LOG_ERROR("mop: the client's CreateSwapChain failed, hr 0x%08X", static_cast<unsigned>(hr));
        return hr;
    }

    RecordSwapChain(*swapChain, device);
    HookSwapChain(*swapChain);
    return hr;
}

HRESULT WINAPI CreateFactoryWrapper(REFIID riid, void** factory)
{
    const HRESULT hr = g_realCreateFactory(riid, factory);
    if (FAILED(hr) || !factory || !*factory)
    {
        return hr;
    }

    if (!g_realCreateSwapChain)
    {
        void* original =
            HookVtableSlot(*factory, kCreateSwapChainSlot, reinterpret_cast<void*>(&CreateSwapChainWrapper));
        if (original)
        {
            g_realCreateSwapChain = reinterpret_cast<CreateSwapChainFn>(original);
            VF_LOG_INFO("mop: CreateSwapChain hooked on factory %p", static_cast<void*>(*factory));
        }
    }
    return hr;
}
}

void* InstallFactoryWrapper(void* realCreateFactory)
{
    g_realCreateFactory = reinterpret_cast<CreateFactoryFn>(realCreateFactory);
    return reinterpret_cast<void*>(&CreateFactoryWrapper);
}

const RenderTarget& CapturedRenderTarget()
{
    return g_target;
}
}
