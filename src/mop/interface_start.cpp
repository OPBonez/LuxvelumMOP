#include "interface_start.h"

#include "depth_selection.h"
#include "vtable_hook.h"
#include "../log.h"

#include <cstdio>
#include <string>

namespace mop
{
namespace
{
constexpr size_t kDrawSlots[] = {12, 13, 20, 21};
constexpr unsigned kDrawKinds = 4;
constexpr UINT kReadSlots = 8;
constexpr unsigned kGlowDivisor = 4;
constexpr unsigned kTallyFrames = 1800;
constexpr unsigned kMostReportedDraws = 24;
constexpr unsigned kMostFailureReports = 4;

using DrawIndexedFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, INT);
using DrawFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT);
using DrawIndexedInstancedFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, UINT, INT, UINT);
using DrawInstancedFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, UINT, UINT);

struct Shape
{
    unsigned width = 0;
    unsigned height = 0;
};

struct Tally
{
    unsigned atDraw = 0;
    unsigned atPresent = 0;
    unsigned missed = 0;
};

void* g_real[kDrawKinds] = {};
WorldFinishedFn g_worldFinished = nullptr;
ID3D11DeviceContext* g_context = nullptr;
ID3D11RenderTargetView* g_scene = nullptr;
ID3D11Resource* g_screen = nullptr;
Shape g_size;
bool g_effectSeen = false;
bool g_reported = false;
unsigned g_failureReports = 0;
unsigned g_draws = 0;
std::string g_drawList;
Tally g_tally;

void STDMETHODCALLTYPE DrawIndexedWrapper(ID3D11DeviceContext* context, UINT count, UINT start, INT base);
void STDMETHODCALLTYPE DrawWrapper(ID3D11DeviceContext* context, UINT count, UINT start);
void STDMETHODCALLTYPE DrawIndexedInstancedWrapper(ID3D11DeviceContext* context, UINT count, UINT instances,
                                                   UINT start, INT base, UINT firstInstance);
void STDMETHODCALLTYPE DrawInstancedWrapper(ID3D11DeviceContext* context, UINT count, UINT instances, UINT start,
                                            UINT firstInstance);

void* const kWrappers[kDrawKinds] = {
    reinterpret_cast<void*>(&DrawIndexedWrapper), reinterpret_cast<void*>(&DrawWrapper),
    reinterpret_cast<void*>(&DrawIndexedInstancedWrapper), reinterpret_cast<void*>(&DrawInstancedWrapper)};

Shape ShapeOf(ID3D11Resource* resource)
{
    D3D11_RESOURCE_DIMENSION dimension = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    if (resource)
    {
        resource->GetType(&dimension);
    }
    if (dimension != D3D11_RESOURCE_DIMENSION_TEXTURE2D)
    {
        return {};
    }
    D3D11_TEXTURE2D_DESC shape = {};
    static_cast<ID3D11Texture2D*>(resource)->GetDesc(&shape);
    return {shape.Width, shape.Height};
}

template <typename View>
ID3D11Resource* TakeResource(View* view)
{
    ID3D11Resource* resource = nullptr;
    if (view)
    {
        view->GetResource(&resource);
        view->Release();
    }
    if (resource)
    {
        resource->Release();
    }
    return resource;
}

bool MadeForTheScreen(const Shape& shape)
{
    return (shape.width == g_size.width && shape.height == g_size.height) ||
           (shape.width == g_size.width / kGlowDivisor && shape.height == g_size.height / kGlowDivisor);
}

bool ReadsAnEffectPicture(ID3D11DeviceContext* context, std::string& read)
{
    ID3D11ShaderResourceView* views[kReadSlots] = {};
    context->PSGetShaderResources(0, kReadSlots, views);
    bool found = false;
    for (UINT slot = 0; slot < kReadSlots; ++slot)
    {
        if (!views[slot])
        {
            continue;
        }
        const Shape shape = ShapeOf(TakeResource(views[slot]));
        found = found || MadeForTheScreen(shape);
        if (!g_reported)
        {
            char entry[40];
            std::snprintf(entry, sizeof(entry), " %u=%ux%u", slot, shape.width, shape.height);
            read += entry;
        }
    }
    return found;
}

void PutDrawsBack()
{
    if (!g_context)
    {
        return;
    }
    void** vtable = *reinterpret_cast<void***>(g_context);
    for (unsigned kind = 0; kind < kDrawKinds; ++kind)
    {
        if (g_real[kind] && vtable[kDrawSlots[kind]] == kWrappers[kind])
        {
            HookVtableSlot(g_context, kDrawSlots[kind], g_real[kind]);
        }
    }
    g_context = nullptr;
}

void LogDraws(const char* outcome)
{
    VF_LOG_INFO("mop: draws after the glow step began, %s:", outcome);
    constexpr size_t kLine = 700;
    for (size_t start = 0; start < g_drawList.size(); start += kLine)
    {
        VF_LOG_INFO("mop:  %s", g_drawList.substr(start, kLine).c_str());
    }
}

void StopAwaiting()
{
    PutDrawsBack();
    if (g_scene)
    {
        g_scene->Release();
        g_scene = nullptr;
    }
    g_effectSeen = false;
}

void FinishWorld(ID3D11DeviceContext* context)
{
    ID3D11RenderTargetView* scene = g_scene;
    scene->AddRef();
    StopAwaiting();
    if (g_worldFinished)
    {
        SuspendDepthSelection(true);
        g_worldFinished(context, scene);
        SuspendDepthSelection(false);
    }
    scene->Release();
}

void BeforeDraw(ID3D11DeviceContext* context, UINT count)
{
    if (!g_scene || context != g_context)
    {
        return;
    }
    ID3D11RenderTargetView* target = nullptr;
    context->OMGetRenderTargets(1, &target, nullptr);
    ID3D11Resource* drawnOn = TakeResource(target);
    const bool onScreen = drawnOn == g_screen;
    std::string read;
    const bool effect = ReadsAnEffectPicture(context, read);
    ++g_draws;
    if (!g_reported && g_draws <= kMostReportedDraws)
    {
        const Shape shape = ShapeOf(drawnOn);
        char entry[80];
        std::snprintf(entry, sizeof(entry), " [%s %ux%u, %u, reads", onScreen ? "SCREEN" : "aside", shape.width,
                      shape.height, count);
        g_drawList += std::string(entry) + read + "]";
    }
    if (!onScreen)
    {
        return;
    }
    if (effect)
    {
        g_effectSeen = true;
        return;
    }
    if (g_effectSeen)
    {
        ++g_tally.atDraw;
        if (!g_reported)
        {
            LogDraws("the last one starts the interface");
            g_reported = true;
        }
        FinishWorld(context);
    }
}

void STDMETHODCALLTYPE DrawIndexedWrapper(ID3D11DeviceContext* context, UINT count, UINT start, INT base)
{
    const auto real = reinterpret_cast<DrawIndexedFn>(g_real[0]);
    BeforeDraw(context, count);
    real(context, count, start, base);
}

void STDMETHODCALLTYPE DrawWrapper(ID3D11DeviceContext* context, UINT count, UINT start)
{
    const auto real = reinterpret_cast<DrawFn>(g_real[1]);
    BeforeDraw(context, count);
    real(context, count, start);
}

void STDMETHODCALLTYPE DrawIndexedInstancedWrapper(ID3D11DeviceContext* context, UINT count, UINT instances,
                                                   UINT start, INT base, UINT firstInstance)
{
    const auto real = reinterpret_cast<DrawIndexedInstancedFn>(g_real[2]);
    BeforeDraw(context, count);
    real(context, count, instances, start, base, firstInstance);
}

void STDMETHODCALLTYPE DrawInstancedWrapper(ID3D11DeviceContext* context, UINT count, UINT instances, UINT start,
                                            UINT firstInstance)
{
    const auto real = reinterpret_cast<DrawInstancedFn>(g_real[3]);
    BeforeDraw(context, count);
    real(context, count, instances, start, firstInstance);
}

void Report()
{
    if (g_tally.atDraw + g_tally.atPresent + g_tally.missed < kTallyFrames)
    {
        return;
    }
    VF_LOG_INFO("mop: the interface's first draw was found in %u frame(s), no draw followed in %u, the glow's last "
                "draw was missed in %u",
                g_tally.atDraw, g_tally.atPresent, g_tally.missed);
    g_tally = Tally();
}
}

void OnWorldFinished(WorldFinishedFn handler)
{
    g_worldFinished = handler;
}

void AwaitInterface(ID3D11DeviceContext* context, ID3D11RenderTargetView* scene)
{
    StopAwaiting();
    if (!g_worldFinished)
    {
        return;
    }
    g_scene = scene;
    g_scene->AddRef();
    g_scene->GetResource(&g_screen);
    g_screen->Release();
    g_size = ShapeOf(g_screen);
    g_context = context;
    g_draws = 0;
    g_drawList.clear();
    KeepAwaitingInterface(context);
}

void KeepAwaitingInterface(ID3D11DeviceContext* context)
{
    if (!g_scene || context != g_context)
    {
        return;
    }
    for (unsigned kind = 0; kind < kDrawKinds; ++kind)
    {
        RenewVtableSlot(context, kDrawSlots[kind], kWrappers[kind], g_real[kind]);
    }
}

void FinishInterfaceFrame(ID3D11DeviceContext* context)
{
    if (g_scene && context == g_context)
    {
        if (g_effectSeen)
        {
            ++g_tally.atPresent;
            FinishWorld(context);
        }
        else
        {
            ++g_tally.missed;
            if (!g_reported && g_failureReports < kMostFailureReports)
            {
                ++g_failureReports;
                LogDraws("the glow's last draw was not among them");
            }
            StopAwaiting();
        }
    }
    Report();
}

void ForgetInterface()
{
    StopAwaiting();
}
}
