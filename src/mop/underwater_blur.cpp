#include "underwater_blur.h"

#include "client_image_18414.h"
#include "../log.h"

#include <windows.h>

#include <cstdint>

namespace mop
{
namespace
{
constexpr uint32_t kBlurChannels = 0x00FFFFFF;
constexpr uint32_t kUnderwaterBlur = 0x00545454;

enum class BlurFound
{
    Unreadable,
    Clients,
    Other
};

unsigned g_leftOut = 0;
unsigned g_others = 0;
unsigned g_unreadable = 0;

bool ClearBlur(uintptr_t pass)
{
    if (!pass)
    {
        return false;
    }
    auto* const colour = reinterpret_cast<volatile uint32_t*>(pass + kPassColour);
    const uint32_t before = *colour;
    if ((before & kBlurChannels) != kUnderwaterBlur)
    {
        return false;
    }
    *colour = before & ~kBlurChannels;
    return true;
}

BlurFound ClearGlowPasses()
{
    __try
    {
        const uintptr_t glow = *g_clientImage.At<const volatile uintptr_t>(kGlowEffectRva);
        if (!glow || *reinterpret_cast<const volatile unsigned*>(glow + kEffectPassCount) <= kGlowLastPass)
        {
            return BlurFound::Unreadable;
        }
        const auto* const passes = *reinterpret_cast<const uintptr_t* const volatile*>(glow + kEffectPasses);
        const uintptr_t still = passes[kGlowLastPass];
        const uintptr_t waving = *reinterpret_cast<const volatile uintptr_t*>(glow + kGlowWavePass);
        const bool stillCleared = ClearBlur(still);
        const bool wavingCleared = ClearBlur(waving);
        return stillCleared || wavingCleared ? BlurFound::Clients : BlurFound::Other;
    }
    __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER
                                                               : EXCEPTION_CONTINUE_SEARCH)
    {
        return BlurFound::Unreadable;
    }
}
}

void LeaveOutUnderwaterBlur()
{
    if (!g_clientImage.attached())
    {
        return;
    }
    switch (ClearGlowPasses())
    {
    case BlurFound::Clients:
        ++g_leftOut;
        break;
    case BlurFound::Other:
        ++g_others;
        break;
    default:
        ++g_unreadable;
        break;
    }
}

void NoteUnderwaterBlurEnded()
{
    if (g_leftOut + g_others + g_unreadable > 0)
    {
        VF_LOG_INFO("mop:   the game's blur left out in %u frame(s), another blur than the water's in %u, no glow "
                    "effect to read in %u",
                    g_leftOut, g_others, g_unreadable);
    }
    g_leftOut = 0;
    g_others = 0;
    g_unreadable = 0;
}
}
