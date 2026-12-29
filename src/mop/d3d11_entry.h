#pragma once

#include <d3d11.h>
#include <dxgi.h>

namespace mop
{
enum class EntryHookResult
{
    Installed,
    InstalledAfterClient,
    ClientNotRecognised,
    LibrariesUnavailable,
    GlobalsUnwritable,
};

struct DeviceCapture
{
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    IDXGISwapChain* swapChain = nullptr;
    D3D_FEATURE_LEVEL featureLevel = static_cast<D3D_FEATURE_LEVEL>(0);
    unsigned creationCount = 0;
};

EntryHookResult InstallD3d11EntryHook();
LONG ClientDirect3DReferenceCount();
const char* DescribeEntryHookResult(EntryHookResult result);
const DeviceCapture& CapturedDevice();
}
