#include <windows.h>

#include <winver.h>

extern "C" __declspec(dllimport) int __cdecl mop_loader_anchor();

namespace
{
HMODULE SystemVersionDll()
{
    static HMODULE module = nullptr;
    if (!module)
    {
        char path[MAX_PATH];
        const UINT length = GetSystemDirectoryA(path, MAX_PATH - 16);
        lstrcpyA(path + length, "\\version.dll");
        module = LoadLibraryA(path);
    }
    return module;
}

template <typename Fn>
Fn Resolve(const char* name)
{
    HMODULE module = SystemVersionDll();
    return module ? reinterpret_cast<Fn>(GetProcAddress(module, name)) : nullptr;
}
}

#define LUXVELUM_FORWARD(ret, name, params, args)                       \
    extern "C" ret WINAPI proxy_##name params                           \
    {                                                                   \
        using Fn = ret(WINAPI*) params;                                 \
        static Fn target = Resolve<Fn>(#name);                          \
        return target args;                                             \
    }

LUXVELUM_FORWARD(BOOL, GetFileVersionInfoA, (LPCSTR a, DWORD b, DWORD c, LPVOID d), (a, b, c, d))
LUXVELUM_FORWARD(BOOL, GetFileVersionInfoW, (LPCWSTR a, DWORD b, DWORD c, LPVOID d), (a, b, c, d))
LUXVELUM_FORWARD(BOOL, GetFileVersionInfoExA, (DWORD a, LPCSTR b, DWORD c, DWORD d, LPVOID e), (a, b, c, d, e))
LUXVELUM_FORWARD(BOOL, GetFileVersionInfoExW, (DWORD a, LPCWSTR b, DWORD c, DWORD d, LPVOID e), (a, b, c, d, e))
LUXVELUM_FORWARD(DWORD, GetFileVersionInfoSizeA, (LPCSTR a, LPDWORD b), (a, b))
LUXVELUM_FORWARD(DWORD, GetFileVersionInfoSizeW, (LPCWSTR a, LPDWORD b), (a, b))
LUXVELUM_FORWARD(DWORD, GetFileVersionInfoSizeExA, (DWORD a, LPCSTR b, LPDWORD c), (a, b, c))
LUXVELUM_FORWARD(DWORD, GetFileVersionInfoSizeExW, (DWORD a, LPCWSTR b, LPDWORD c), (a, b, c))
LUXVELUM_FORWARD(BOOL, GetFileVersionInfoByHandle, (DWORD a, HANDLE b, DWORD c, LPVOID d), (a, b, c, d))
LUXVELUM_FORWARD(DWORD, VerFindFileA,
                 (DWORD a, LPCSTR b, LPCSTR c, LPCSTR d, LPSTR e, PUINT f, LPSTR g, PUINT h),
                 (a, b, c, d, e, f, g, h))
LUXVELUM_FORWARD(DWORD, VerFindFileW,
                 (DWORD a, LPCWSTR b, LPCWSTR c, LPCWSTR d, LPWSTR e, PUINT f, LPWSTR g, PUINT h),
                 (a, b, c, d, e, f, g, h))
LUXVELUM_FORWARD(DWORD, VerInstallFileA,
                 (DWORD a, LPCSTR b, LPCSTR c, LPCSTR d, LPCSTR e, LPCSTR f, LPSTR g, PUINT h),
                 (a, b, c, d, e, f, g, h))
LUXVELUM_FORWARD(DWORD, VerInstallFileW,
                 (DWORD a, LPCWSTR b, LPCWSTR c, LPCWSTR d, LPCWSTR e, LPCWSTR f, LPWSTR g, PUINT h),
                 (a, b, c, d, e, f, g, h))
LUXVELUM_FORWARD(DWORD, VerLanguageNameA, (DWORD a, LPSTR b, DWORD c), (a, b, c))
LUXVELUM_FORWARD(DWORD, VerLanguageNameW, (DWORD a, LPWSTR b, DWORD c), (a, b, c))
LUXVELUM_FORWARD(BOOL, VerQueryValueA, (LPCVOID a, LPCSTR b, LPVOID* c, PUINT d), (a, b, c, d))
LUXVELUM_FORWARD(BOOL, VerQueryValueW, (LPCVOID a, LPCWSTR b, LPVOID* c, PUINT d), (a, b, c, d))

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(instance);
        mop_loader_anchor();
    }
    return TRUE;
}
