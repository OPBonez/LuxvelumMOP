#include "panel_host.h"

#include "live_panel.h"
#include "pipeline_state.h"
#include "../log.h"

#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"

#include <windows.h>
#include <windowsx.h>

#include <algorithm>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND window, UINT message, WPARAM wide, LPARAM low);

namespace mop
{
namespace
{
constexpr int kPanelKey = VK_INSERT;
constexpr float kFontPixels = 16.0f;
constexpr float kReferenceHeight = 1080.0f;
constexpr float kLeastFrameSeconds = 1.0f / 1000.0f;

class Lock
{
public:
    Lock() { InitializeCriticalSection(&m_section); }
    void Enter() { EnterCriticalSection(&m_section); }
    void Leave() { LeaveCriticalSection(&m_section); }

private:
    CRITICAL_SECTION m_section;
};

struct ChainedWindow
{
    HWND window = nullptr;
    WNDPROC client = nullptr;
    bool unicode = false;
};

struct Host
{
    bool allowed = false;
    bool failed = false;
    bool visible = false;
    bool keyHeld = false;
    bool releaseFocus = false;
    bool drawnOnce = false;
    ID3D11Device* device = nullptr;
    HWND window = nullptr;
    unsigned width = 0;
    unsigned height = 0;
    float scale = 0.0f;
    unsigned heldButtons = 0;
};

struct FrameTarget
{
    ID3D11Texture2D* backBuffer;
    ID3D11RenderTargetView* view;
};

Lock g_lock;
Host g_host;
ChainedWindow g_chain;

LRESULT CALLBACK PanelWindowProc(HWND window, UINT message, WPARAM wide, LPARAM low);

LONG_PTR ProcedureOf(const ChainedWindow& chain)
{
    return chain.unicode ? GetWindowLongPtrW(chain.window, GWLP_WNDPROC)
                         : GetWindowLongPtrA(chain.window, GWLP_WNDPROC);
}

LONG_PTR ReplaceProcedure(HWND window, bool unicode, LONG_PTR procedure)
{
    return unicode ? SetWindowLongPtrW(window, GWLP_WNDPROC, procedure)
                   : SetWindowLongPtrA(window, GWLP_WNDPROC, procedure);
}

bool Unchain()
{
    if (!g_chain.window)
    {
        return true;
    }
    if (ProcedureOf(g_chain) != reinterpret_cast<LONG_PTR>(&PanelWindowProc))
    {
        return false;
    }
    ReplaceProcedure(g_chain.window, g_chain.unicode, reinterpret_cast<LONG_PTR>(g_chain.client));
    g_chain = ChainedWindow();
    return true;
}

bool Chain(HWND window)
{
    if (g_chain.window == window)
    {
        return true;
    }
    if (!Unchain())
    {
        return false;
    }
    ChainedWindow chain;
    chain.window = window;
    chain.unicode = IsWindowUnicode(window) != FALSE;
    chain.client = reinterpret_cast<WNDPROC>(ProcedureOf(chain));
    if (!chain.client)
    {
        return false;
    }
    g_chain = chain;
    if (ReplaceProcedure(window, chain.unicode, reinterpret_cast<LONG_PTR>(&PanelWindowProc)))
    {
        return true;
    }
    g_chain = ChainedWindow();
    return false;
}

POINT InPicture(HWND window, POINT point)
{
    RECT client = {};
    if (!g_host.width || !GetClientRect(window, &client) || client.right <= 0 || client.bottom <= 0)
    {
        return point;
    }
    return {MulDiv(point.x, static_cast<int>(g_host.width), client.right),
            MulDiv(point.y, static_cast<int>(g_host.height), client.bottom)};
}

void FeedCursor(HWND window)
{
    POINT point = {};
    if (GetCursorPos(&point) && ScreenToClient(window, &point))
    {
        point = InPicture(window, point);
        ImGui::GetIO().AddMousePosEvent(static_cast<float>(point.x), static_cast<float>(point.y));
    }
}

void ApplyScale(float scale)
{
    if (scale == g_host.scale)
    {
        return;
    }
    g_host.scale = scale;
    ImGuiStyle style;
    ImGui::StyleColorsDark(&style);
    style.ScaleAllSizes(scale);
    style.FontScaleDpi = scale;
    ImGui::GetStyle() = style;
}

void StopImGui()
{
    if (!g_host.device)
    {
        return;
    }
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    g_host.device = nullptr;
    g_host.window = nullptr;
    g_host.scale = 0.0f;
}

bool StartImGui(const RenderTarget& target)
{
    if (g_host.device == target.device && g_host.window == target.window)
    {
        return true;
    }
    StopImGui();
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    ImFontConfig font;
    font.SizePixels = kFontPixels;
    io.Fonts->AddFontDefaultVector(&font);
    if (!ImGui_ImplWin32_Init(target.window))
    {
        ImGui::DestroyContext();
        return false;
    }
    if (!ImGui_ImplDX11_Init(target.device, target.context))
    {
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        return false;
    }
    g_host.device = target.device;
    g_host.window = target.window;
    VF_LOG_INFO("mop: the settings panel is ready, window on thread %lu, picture on thread %lu",
                GetWindowThreadProcessId(target.window, nullptr), GetCurrentThreadId());
    return true;
}

void Hide()
{
    g_host.visible = false;
    if (g_host.heldButtons != 0 && GetCapture() == g_host.window)
    {
        ReleaseCapture();
    }
    g_host.heldButtons = 0;
    const bool unchained = Unchain();
    VF_LOG_INFO("mop: the settings panel closed%s", unchained ? "" : ", another program follows our window procedure");
}

void Show(const RenderTarget& target)
{
    if (!StartImGui(target) || !Chain(target.window))
    {
        VF_LOG_ERROR("mop: the settings panel could not start");
        g_host.failed = true;
        return;
    }
    g_host.visible = true;
    g_host.releaseFocus = true;
    g_host.heldButtons = 0;
    ImGuiIO& io = ImGui::GetIO();
    io.ClearInputKeys();
    io.ClearInputMouse();
    FeedCursor(target.window);
    VF_LOG_INFO("mop: the settings panel opened");
}

bool Held(int key)
{
    return (GetAsyncKeyState(key) & 0x8000) != 0;
}

bool PanelKeyPressed(HWND window)
{
    const bool held = GetForegroundWindow() == window && Held(kPanelKey) && !Held(VK_CONTROL) && !Held(VK_SHIFT) &&
                      !Held(VK_MENU);
    const bool pressed = held && !g_host.keyHeld;
    g_host.keyHeld = held;
    return pressed;
}

unsigned ButtonOf(UINT message, WPARAM wide)
{
    switch (message)
    {
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_LBUTTONDBLCLK:
        return 1u << 0;
    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP:
    case WM_RBUTTONDBLCLK:
        return 1u << 1;
    case WM_MBUTTONDOWN:
    case WM_MBUTTONUP:
    case WM_MBUTTONDBLCLK:
        return 1u << 2;
    case WM_XBUTTONDOWN:
    case WM_XBUTTONUP:
    case WM_XBUTTONDBLCLK:
        return GET_XBUTTON_WPARAM(wide) == XBUTTON1 ? 1u << 3 : 1u << 4;
    default:
        return 0;
    }
}

bool Releases(UINT message)
{
    return message == WM_LBUTTONUP || message == WM_RBUTTONUP || message == WM_MBUTTONUP || message == WM_XBUTTONUP;
}

bool TakesButton(UINT message, unsigned button, bool overPanel)
{
    if (Releases(message))
    {
        const bool ours = (g_host.heldButtons & button) != 0;
        g_host.heldButtons &= ~button;
        return ours;
    }
    g_host.heldButtons = overPanel ? g_host.heldButtons | button : g_host.heldButtons & ~button;
    return overPanel;
}

bool TakesMessage(HWND window, UINT message, WPARAM wide, LPARAM low)
{
    if (!g_host.visible || g_host.failed || window != g_host.window)
    {
        return false;
    }
    LPARAM place = low;
    if (message == WM_MOUSEMOVE)
    {
        const POINT point = InPicture(window, {GET_X_LPARAM(low), GET_Y_LPARAM(low)});
        place = MAKELPARAM(point.x, point.y);
    }
    ImGui_ImplWin32_WndProcHandler(window, message, wide, place);
    const ImGuiIO& io = ImGui::GetIO();
    if (const unsigned button = ButtonOf(message, wide))
    {
        return TakesButton(message, button, io.WantCaptureMouse);
    }
    switch (message)
    {
    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL:
        return io.WantCaptureMouse;
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
    case WM_CHAR:
    case WM_SYSCHAR:
    case WM_DEADCHAR:
    case WM_SYSDEADCHAR:
        return io.WantCaptureKeyboard;
    default:
        return false;
    }
}

int AfterFault(unsigned code, const char* where)
{
    VF_LOG_ERROR("mop: exception 0x%08X in the settings panel's %s, it stays closed", code, where);
    g_host.failed = true;
    g_host.visible = false;
    return EXCEPTION_EXECUTE_HANDLER;
}

bool TakesMessageGuarded(HWND window, UINT message, WPARAM wide, LPARAM low)
{
    bool taken = false;
    g_lock.Enter();
    __try
    {
        taken = TakesMessage(window, message, wide, low);
    }
    __except (AfterFault(GetExceptionCode(), "input"))
    {
        taken = false;
    }
    g_lock.Leave();
    return taken;
}

LRESULT CALLBACK PanelWindowProc(HWND window, UINT message, WPARAM wide, LPARAM low)
{
    g_lock.Enter();
    const ChainedWindow chain = g_chain;
    g_lock.Leave();
    if (!chain.client)
    {
        const LONG_PTR now = GetWindowLongPtrA(window, GWLP_WNDPROC);
        return now == reinterpret_cast<LONG_PTR>(&PanelWindowProc)
                   ? DefWindowProcA(window, message, wide, low)
                   : CallWindowProcA(reinterpret_cast<WNDPROC>(now), window, message, wide, low);
    }
    if (TakesMessageGuarded(window, message, wide, low))
    {
        return 0;
    }
    if (message == WM_NCDESTROY && window == chain.window)
    {
        g_lock.Enter();
        g_chain = ChainedWindow();
        g_host.visible = false;
        g_lock.Leave();
    }
    return chain.unicode ? CallWindowProcW(chain.client, window, message, wide, low)
                         : CallWindowProcA(chain.client, window, message, wide, low);
}

void FeedModifiers(ImGuiIO& io)
{
    io.AddKeyEvent(ImGuiMod_Ctrl, Held(VK_CONTROL));
    io.AddKeyEvent(ImGuiMod_Shift, Held(VK_SHIFT));
    io.AddKeyEvent(ImGuiMod_Alt, Held(VK_MENU));
}

void BuildFrame(const RenderTarget& target)
{
    g_host.width = target.width;
    g_host.height = target.height;
    ApplyScale(std::max(1.0f, static_cast<float>(target.height) / kReferenceHeight));
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGuiIO& io = ImGui::GetIO();
    FeedModifiers(io);
    io.DisplaySize = ImVec2(static_cast<float>(target.width), static_cast<float>(target.height));
    io.DeltaTime = std::max(io.DeltaTime, kLeastFrameSeconds);
    ImGui::NewFrame();
    if (g_host.releaseFocus)
    {
        g_host.releaseFocus = false;
        ImGui::SetWindowFocus(nullptr);
    }
    bool open = true;
    DrawLivePanel(open);
    ImGui::Render();
    if (!open)
    {
        Hide();
    }
}

void DrawFrame(const RenderTarget& target, FrameTarget& frame)
{
    BuildFrame(target);
    void** const backBuffer = reinterpret_cast<void**>(&frame.backBuffer);
    if (FAILED(target.swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), backBuffer)) ||
        FAILED(target.device->CreateRenderTargetView(frame.backBuffer, nullptr, &frame.view)))
    {
        return;
    }
    PipelineState state;
    SavePipelineState(target.context, state);
    target.context->OMSetRenderTargets(1, &frame.view, nullptr);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    RestorePipelineState(target.context, state);
    if (!g_host.drawnOnce)
    {
        g_host.drawnOnce = true;
        VF_LOG_INFO("mop: the settings panel drawn over the %ux%u picture", target.width, target.height);
    }
}

void PollAndDraw(const RenderTarget& target, FrameTarget& frame)
{
    if (g_host.visible && (target.window != g_host.window || target.device != g_host.device))
    {
        Hide();
    }
    if (PanelKeyPressed(target.window))
    {
        g_host.visible ? Hide() : Show(target);
    }
    if (g_host.visible && !g_host.failed)
    {
        DrawFrame(target, frame);
    }
}

void PollAndDrawGuarded(const RenderTarget& target)
{
    FrameTarget frame = {};
    g_lock.Enter();
    __try
    {
        PollAndDraw(target, frame);
    }
    __except (AfterFault(GetExceptionCode(), "frame"))
    {
    }
    if (frame.view)
    {
        frame.view->Release();
    }
    if (frame.backBuffer)
    {
        frame.backBuffer->Release();
    }
    g_lock.Leave();
}
}

void AllowPanel(bool allowed)
{
    g_host.allowed = allowed;
    VF_LOG_INFO("mop: the settings panel %s", allowed ? "opens with Insert" : "is off");
}

void FinishPanelFrame(const RenderTarget& target)
{
    if (g_host.allowed && !g_host.failed && target.swapChain && target.device && target.context && target.window)
    {
        PollAndDrawGuarded(target);
    }
}
}
