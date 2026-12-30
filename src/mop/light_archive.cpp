#include "light_archive.h"

#include <windows.h>

#include <cstdint>
#include <cstring>

#include "client_image_18414.h"
#include "world_state.h"
#include "../log.h"

namespace mop
{
namespace
{
using OpenArchiveFn = int (*)(const char* path, unsigned priority, unsigned flags, void** archive);

constexpr char kLightArchive[] = "Data\\patch-N.mpq";
constexpr unsigned kAboveClientArchives = 0x201;
constexpr int kArchiveCountWhileLoading = 0x80;
constexpr unsigned char kOpenArchiveStart[] = {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x6C, 0x24, 0x10,
                                               0x56, 0x57, 0x41, 0x54, 0x48, 0x81, 0xEC, 0x30, 0x04, 0x00, 0x00};

bool g_allowed = true;
bool g_tried = false;
bool g_reported = false;

bool ClientArchivesAreOpen()
{
    const int count = *g_clientImage.At<const volatile int>(kArchiveCountRva);
    return count > 0 && count < kArchiveCountWhileLoading;
}

bool OpenArchiveIsUnchanged()
{
    return std::memcmp(g_clientImage.At<const void>(kOpenArchiveRva), kOpenArchiveStart, sizeof(kOpenArchiveStart)) == 0;
}

bool OpenInClient()
{
    __try
    {
        void* archive = nullptr;
        const auto open = reinterpret_cast<OpenArchiveFn>(g_clientImage.Resolve(kOpenArchiveRva));
        const unsigned flags = *g_clientImage.At<const volatile unsigned>(kArchiveFlagsRva);
        return open(kLightArchive, kAboveClientArchives, flags, &archive) != 0 && archive != nullptr;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}
}

void AllowLightArchive(bool allowed)
{
    g_allowed = allowed;
}

void OpenLightArchive()
{
    if (g_tried || !g_allowed || !g_clientImage.attached())
    {
        return;
    }
    if (GetFileAttributesA(kLightArchive) == INVALID_FILE_ATTRIBUTES)
    {
        g_tried = true;
        VF_LOG_INFO("mop: darker nights off, there is no %s", kLightArchive);
        return;
    }
    if (!ClientArchivesAreOpen())
    {
        return;
    }
    g_tried = true;
    if (!OpenArchiveIsUnchanged())
    {
        VF_LOG_ERROR("mop: darker nights off, the client's archive function is not the expected one");
        return;
    }
    if (*g_clientImage.At<const volatile int>(kLightTableRowsRva) > 0)
    {
        VF_LOG_ERROR("mop: darker nights off, the client had already read its light table");
        return;
    }
    if (OpenInClient())
    {
        VF_LOG_INFO("mop: %s opened above the client's archives", kLightArchive);
    }
    else
    {
        VF_LOG_ERROR("mop: the client could not open %s", kLightArchive);
    }
}

void ReportLightTable()
{
    if (g_reported || !InWorld())
    {
        return;
    }
    const int rows = *g_clientImage.At<const volatile int>(kLightTableRowsRva);
    if (rows > 0)
    {
        g_reported = true;
        VF_LOG_INFO("mop: the client's light table holds %d rows", rows);
    }
}
}
