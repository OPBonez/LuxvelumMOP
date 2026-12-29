#include <windows.h>

#include <string>

#include "client_image_18414.h"
#include "d3d11_entry.h"
#include "../install_paths.h"
#include "../log.h"

extern "C" __declspec(dllexport) int __cdecl mop_loader_anchor()
{
    return 1;
}

namespace
{
std::string ClientFolder()
{
    char path[MAX_PATH] = {};
    const DWORD length = GetModuleFileNameA(nullptr, path, MAX_PATH);
    if (length == 0 || length >= MAX_PATH)
    {
        return std::string();
    }
    const std::string full(path, length);
    const size_t slash = full.find_last_of("\\/");
    return slash == std::string::npos ? std::string() : full.substr(0, slash + 1);
}

void ReportInstall(mop::EntryHookResult result)
{
    const bool installed =
        result == mop::EntryHookResult::Installed || result == mop::EntryHookResult::InstalledAfterClient;
    if (!installed)
    {
        VF_LOG_ERROR("mop: Direct3D 11 entry hook not installed: %s", mop::DescribeEntryHookResult(result));
        return;
    }

    VF_LOG_INFO("mop: attached to build 18414 at base 0x%llX, image 0x%llX bytes",
                static_cast<unsigned long long>(mop::g_clientImage.base()),
                static_cast<unsigned long long>(mop::g_clientImage.imageSize()));
    VF_LOG_INFO("mop: Direct3D 11 entry hook %s, client library references %ld",
                mop::DescribeEntryHookResult(result), mop::ClientDirect3DReferenceCount());
}

DWORD WINAPI InstallThread(LPVOID)
{
    ReportInstall(mop::InstallD3d11EntryHook());
    return 0;
}

void StartLuxvelum()
{
    const InstallPaths paths = ClientInstallPaths(ClientFolder());
    LogOpen(paths.log.c_str());
    LogSetLevel(static_cast<int>(LogLevel::Debug));
    VF_LOG_INFO("mop: Luxvelum64 attached in %s, logging to %s", ClientFolder().c_str(), LogPath());

    HANDLE thread = CreateThread(nullptr, 0, &InstallThread, nullptr, 0, nullptr);
    if (thread)
    {
        CloseHandle(thread);
    }
    else
    {
        VF_LOG_ERROR("mop: the install thread could not be created");
    }
}
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(instance);
        StartLuxvelum();
    }
    return TRUE;
}
