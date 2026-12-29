#pragma once

#include <windows.h>

#include <cstddef>

namespace mop
{
inline void* HookVtableSlot(void* object, size_t index, void* replacement)
{
    if (!object || !replacement)
    {
        return nullptr;
    }

    void** vtable = *reinterpret_cast<void***>(object);
    void** slot = &vtable[index];

    DWORD previous = 0;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &previous))
    {
        return nullptr;
    }

    void* original = *slot;
    if (original == replacement)
    {
        VirtualProtect(slot, sizeof(void*), previous, &previous);
        return nullptr;
    }

    *slot = replacement;
    VirtualProtect(slot, sizeof(void*), previous, &previous);
    return original;
}

inline bool RenewVtableSlot(void* object, size_t index, void* replacement, void*& original)
{
    void* replaced = HookVtableSlot(object, index, replacement);
    if (!replaced)
    {
        return false;
    }
    original = replaced;
    return true;
}
}
