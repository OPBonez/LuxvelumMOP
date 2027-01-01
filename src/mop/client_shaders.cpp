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

bool VariantOf(uintptr_t rva, uintptr_t inUse, unsigned& variant)
{
    const uintptr_t effect = ReadPointer(g_clientImage.Resolve(rva));
    const uintptr_t first = effect ? ReadPointer(effect + kEffectVariants) : 0;
    const uintptr_t count = effect ? *reinterpret_cast<const uint32_t*>(effect + kEffectVariantCount) : 0;
    if (!first || inUse < first || inUse >= first + count * kShaderSize)
    {
        return false;
    }
    variant = static_cast<unsigned>((inUse - first) / kShaderSize);
    return true;
}
}

uintptr_t ClientShaderInState(uintptr_t state)
{
    const uintptr_t device = ReadPointer(g_clientImage.Resolve(kGraphicsDeviceRva));
    const uintptr_t states = device ? ReadPointer(device + kDeviceStates) : 0;
    return states ? ReadPointer(states + state * kDeviceStateSize) : 0;
}

WaterShaderChoice WaterShaderInUse(ID3D11PixelShader* shader)
{
    if (!shader || !g_clientImage.attached())
    {
        return {};
    }
    const uintptr_t inUse = ClientShaderInState(kPixelShaderState);
    if (!inUse || ReadPointer(inUse) != reinterpret_cast<uintptr_t>(shader))
    {
        return {};
    }
    for (const WaterFamily& family : kFamilies)
    {
        unsigned variant = 0;
        if (VariantOf(family.rva, inUse, variant))
        {
            return {family.kind, variant};
        }
    }
    return {};
}

RippleShader RippleShaderInUse(ID3D11PixelShader* shader)
{
    if (!shader || !g_clientImage.attached())
    {
        return RippleShader::None;
    }
    const uintptr_t inUse = ClientShaderInState(kPixelShaderState);
    if (!inUse || ReadPointer(inUse) != reinterpret_cast<uintptr_t>(shader))
    {
        return RippleShader::None;
    }
    unsigned variant = 0;
    if (VariantOf(kRippleSpreadShaderRva, inUse, variant))
    {
        return RippleShader::Spread;
    }
    return VariantOf(kRippleDiscShaderRva, inUse, variant) ? RippleShader::Discs : RippleShader::None;
}

GrassShaderChoice GrassShaderInUse(ID3D11VertexShader* shader)
{
    if (!shader || !g_clientImage.attached())
    {
        return {};
    }
    const uintptr_t inUse = ClientShaderInState(kVertexShaderState);
    if (!inUse || ReadPointer(inUse) != reinterpret_cast<uintptr_t>(shader))
    {
        return {};
    }
    unsigned variant = 0;
    if (VariantOf(kGrassShaderRva, inUse, variant))
    {
        return {GrassShader::Drawn, variant};
    }
    if (VariantOf(kGrassDepthShaderRva, inUse, variant))
    {
        return {GrassShader::DepthOnly, variant};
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
