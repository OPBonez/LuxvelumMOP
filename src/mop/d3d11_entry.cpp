#include "d3d11_entry.h"

#include "client_image_18414.h"
#include "depth_access.h"
#include "dxgi_capture.h"
#include "light_archive.h"
#include "../log.h"

namespace mop
{
namespace
{
using CreateDeviceFn = HRESULT(WINAPI*)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL*,
                                        UINT, UINT, ID3D11Device**, D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);

CreateDeviceFn g_realCreateDevice = nullptr;
DeviceCapture g_capture;

const char* FeatureLevelName(D3D_FEATURE_LEVEL level)
{
    switch (level)
    {
    case D3D_FEATURE_LEVEL_11_1: return "11_1";
    case D3D_FEATURE_LEVEL_11_0: return "11_0";
    case D3D_FEATURE_LEVEL_10_1: return "10_1";
    case D3D_FEATURE_LEVEL_10_0: return "10_0";
    case D3D_FEATURE_LEVEL_9_3: return "9_3";
    default: return "unknown";
    }
}

void DescribeAdapter(ID3D11Device* device)
{
    IDXGIDevice* dxgiDevice = nullptr;
    if (FAILED(device->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgiDevice))))
    {
        return;
    }

    IDXGIAdapter* adapter = nullptr;
    if (SUCCEEDED(dxgiDevice->GetAdapter(&adapter)))
    {
        DXGI_ADAPTER_DESC description = {};
        if (SUCCEEDED(adapter->GetDesc(&description)))
        {
            VF_LOG_INFO("mop: adapter vendor 0x%04X device 0x%04X video memory %llu MiB", description.VendorId,
                        description.DeviceId,
                        static_cast<unsigned long long>(description.DedicatedVideoMemory / (1024 * 1024)));
        }
        adapter->Release();
    }
    dxgiDevice->Release();
}

HRESULT WINAPI CreateDeviceWrapper(IDXGIAdapter* adapter, D3D_DRIVER_TYPE driverType, HMODULE software, UINT flags,
                                   const D3D_FEATURE_LEVEL* featureLevels, UINT featureLevelCount, UINT sdkVersion,
                                   ID3D11Device** device, D3D_FEATURE_LEVEL* obtainedLevel,
                                   ID3D11DeviceContext** context)
{
    const HRESULT hr = g_realCreateDevice(adapter, driverType, software, flags, featureLevels, featureLevelCount,
                                          sdkVersion, device, obtainedLevel, context);
    if (FAILED(hr))
    {
        VF_LOG_ERROR("mop: the client's D3D11CreateDevice failed, hr 0x%08X", static_cast<unsigned>(hr));
        return hr;
    }

    ++g_capture.creationCount;
    OpenLightArchive();

    ID3D11Device* created = device ? *device : nullptr;
    if (!created)
    {
        VF_LOG_INFO("mop: call %u was a capability probe, feature level %s, flags 0x%X", g_capture.creationCount,
                    FeatureLevelName(obtainedLevel ? *obtainedLevel : static_cast<D3D_FEATURE_LEVEL>(0)), flags);
        return hr;
    }

    g_capture.device = created;
    g_capture.context = context ? *context : nullptr;
    g_capture.featureLevel = obtainedLevel ? *obtainedLevel : static_cast<D3D_FEATURE_LEVEL>(0);

    VF_LOG_INFO("mop: call %u created device %p, context %p, feature level %s, flags 0x%X", g_capture.creationCount,
                static_cast<void*>(g_capture.device), static_cast<void*>(g_capture.context),
                FeatureLevelName(g_capture.featureLevel), flags);
    DescribeAdapter(created);
    InstallDepthAccess(created);
    return hr;
}

bool WriteGlobal(uintptr_t rva, void* value)
{
    void* target = g_clientImage.At<void>(rva);
    DWORD previous = 0;
    if (!VirtualProtect(target, sizeof(void*), PAGE_READWRITE, &previous))
    {
        return false;
    }
    *reinterpret_cast<void**>(target) = value;
    VirtualProtect(target, sizeof(void*), previous, &previous);
    return true;
}
}

EntryHookResult InstallD3d11EntryHook()
{
    if (!g_clientImage.Attach())
    {
        return EntryHookResult::ClientNotRecognised;
    }

    HMODULE d3d11 = LoadLibraryA("d3d11.dll");
    HMODULE dxgi = LoadLibraryA("dxgi.dll");
    if (!d3d11 || !dxgi)
    {
        return EntryHookResult::LibrariesUnavailable;
    }

    g_realCreateDevice = reinterpret_cast<CreateDeviceFn>(GetProcAddress(d3d11, "D3D11CreateDevice"));
    void* createFactory = reinterpret_cast<void*>(GetProcAddress(dxgi, "CreateDXGIFactory1"));
    if (!g_realCreateDevice || !createFactory)
    {
        return EntryHookResult::LibrariesUnavailable;
    }

    auto* referenceCount = g_clientImage.At<volatile LONG>(kLoadedOnceRva);
    void* wrapper = reinterpret_cast<void*>(&CreateDeviceWrapper);

    if (InterlockedCompareExchange(referenceCount, 1, 0) == 0)
    {
        const bool written = WriteGlobal(kD3d11ModuleRva, d3d11) && WriteGlobal(kDxgiModuleRva, dxgi) &&
                             WriteGlobal(kCreateDXGIFactory1Rva, InstallFactoryWrapper(createFactory)) &&
                             WriteGlobal(kD3d11CreateDeviceRva, wrapper);
        if (!written)
        {
            InterlockedExchange(referenceCount, 0);
            return EntryHookResult::GlobalsUnwritable;
        }
        return EntryHookResult::Installed;
    }

    void** clientEntry = g_clientImage.At<void*>(kD3d11CreateDeviceRva);
    if (*clientEntry != nullptr && *clientEntry != wrapper)
    {
        g_realCreateDevice = reinterpret_cast<CreateDeviceFn>(*clientEntry);
    }

    void** clientFactoryEntry = g_clientImage.At<void*>(kCreateDXGIFactory1Rva);
    void* clientFactory = *clientFactoryEntry ? *clientFactoryEntry : createFactory;
    if (!WriteGlobal(kCreateDXGIFactory1Rva, InstallFactoryWrapper(clientFactory)) ||
        !WriteGlobal(kD3d11CreateDeviceRva, wrapper))
    {
        return EntryHookResult::GlobalsUnwritable;
    }
    return EntryHookResult::InstalledAfterClient;
}

const char* DescribeEntryHookResult(EntryHookResult result)
{
    switch (result)
    {
    case EntryHookResult::Installed: return "installed before the client loaded Direct3D";
    case EntryHookResult::InstalledAfterClient: return "installed after the client had loaded Direct3D";
    case EntryHookResult::ClientNotRecognised: return "the client is not build 18414";
    case EntryHookResult::LibrariesUnavailable: return "d3d11.dll or dxgi.dll did not resolve";
    case EntryHookResult::GlobalsUnwritable: return "the client's Direct3D globals could not be written";
    default: return "unknown";
    }
}

LONG ClientDirect3DReferenceCount()
{
    if (!g_clientImage.attached())
    {
        return -1;
    }
    return *g_clientImage.At<volatile LONG>(kLoadedOnceRva);
}

const DeviceCapture& CapturedDevice()
{
    return g_capture;
}
}
