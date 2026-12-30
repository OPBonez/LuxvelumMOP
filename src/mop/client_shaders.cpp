#include "client_shaders.h"

#include "client_image_18414.h"

namespace mop
{
namespace
{
struct WaterFamily
{
    WaterShader kind;
    uintptr_t rva;
};

constexpr WaterFamily kFamilies[] = {
    {WaterShader::FromAbove, kWaterAboveShaderRva},
    {WaterShader::FromBelow, kWaterBelowShaderRva},
    {WaterShader::FogFromAbove, kWaterFogShaderRva},
};

uintptr_t ReadPointer(uintptr_t address)
{
    return *reinterpret_cast<const uintptr_t*>(address);
}

uintptr_t PixelShaderInUse()
{
    const uintptr_t device = ReadPointer(g_clientImage.Resolve(kGraphicsDeviceRva));
    const uintptr_t states = device ? ReadPointer(device + kDeviceStates) : 0;
    return states ? ReadPointer(states + kPixelShaderState * kDeviceStateSize) : 0;
}
}

WaterShaderChoice WaterShaderInUse(ID3D11PixelShader* shader)
{
    if (!shader || !g_clientImage.attached())
    {
        return {};
    }
    const uintptr_t inUse = PixelShaderInUse();
    if (!inUse)
    {
        return {};
    }
    for (const WaterFamily& family : kFamilies)
    {
        const uintptr_t effect = ReadPointer(g_clientImage.Resolve(family.rva));
        if (!effect)
        {
            continue;
        }
        const uintptr_t first = ReadPointer(effect + kEffectVariants);
        const uintptr_t count = *reinterpret_cast<const uint32_t*>(effect + kEffectVariantCount);
        if (first && inUse >= first && inUse < first + count * kShaderSize)
        {
            const bool same = ReadPointer(inUse) == reinterpret_cast<uintptr_t>(shader);
            return same ? WaterShaderChoice{family.kind, static_cast<unsigned>((inUse - first) / kShaderSize)}
                        : WaterShaderChoice{};
        }
    }
    return {};
}

const char* NameOf(WaterShader kind)
{
    switch (kind)
    {
    case WaterShader::FromAbove:
        return "seen from above";
    case WaterShader::FromBelow:
        return "seen from below";
    case WaterShader::FogFromAbove:
        return "far away in the fog";
    default:
        return "not water";
    }
}
}
