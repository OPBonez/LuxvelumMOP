#include "client_image_18414.h"

namespace mop
{
ClientImage18414 g_clientImage;

bool ClientImage18414::Attach()
{
    attached_ = false;
    base_ = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    if (base_ == 0)
    {
        return false;
    }

    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base_);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE)
    {
        return false;
    }

    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base_ + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC ||
        nt->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64)
    {
        return false;
    }

    imageSize_ = nt->OptionalHeader.SizeOfImage;
    attached_ = TimestampMatches();
    return attached_;
}

bool ClientImage18414::TimestampMatches() const
{
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base_);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base_ + dos->e_lfanew);
    return nt->FileHeader.TimeDateStamp == kClientTimestamp;
}
}
