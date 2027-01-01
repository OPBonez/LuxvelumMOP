#include "client_effects.h"

#include "client_image_18414.h"
#include "client_shaders.h"

#include <cstring>
#include <string>
#include <unordered_map>

namespace mop
{
namespace
{
constexpr unsigned kLongestName = 64;
constexpr uint32_t kMostBuckets = 0x10000;
constexpr unsigned kLongestChain = 4096;
constexpr unsigned kOneModelBytes = 30 * 16;
constexpr const char* kFoggedVertexShaders[] = {"Diffuse_", "CDiffuse_", "Color_"};
constexpr const char* kFoggedPixelShaders[] = {"Combiners_", "Illum"};

struct KnownShader
{
    uintptr_t direct3dShader = 0;
    std::string name;
    bool found = false;
    bool takesFog = false;
    unsigned constantBytes = 0;
};

std::unordered_map<uintptr_t, KnownShader> g_known;

template <typename T>
T Read(uintptr_t address)
{
    return *reinterpret_cast<const T*>(address);
}

bool NameFromTheTable(uintptr_t table, uintptr_t shader, char* name)
{
    __try
    {
        const uint32_t mask = Read<uint32_t>(table + kShaderTableMask);
        const uintptr_t buckets = Read<uintptr_t>(table + kShaderTableBuckets);
        if (mask >= kMostBuckets || !buckets)
        {
            return false;
        }
        for (uint32_t index = 0; index <= mask; ++index)
        {
            const uintptr_t bucket = buckets + index * kShaderBucketSize;
            const intptr_t link = Read<int32_t>(bucket);
            uintptr_t entry = Read<uintptr_t>(bucket + kShaderBucketFirst);
            for (unsigned step = 0; step < kLongestChain && entry && !(entry & 1); ++step)
            {
                const uintptr_t first = Read<uintptr_t>(entry + kEffectVariants);
                const uintptr_t count = Read<uint32_t>(entry + kEffectVariantCount);
                if (first && shader >= first && shader < first + count * kShaderSize)
                {
                    const char* const text = reinterpret_cast<const char*>(Read<uintptr_t>(entry + kEffectName));
                    strncpy_s(name, kLongestName, text, _TRUNCATE);
                    return true;
                }
                entry = Read<uintptr_t>(entry + link + kShaderLinkNext);
            }
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
    return false;
}

template <size_t Count>
bool StartsWithOneOf(const std::string& name, const char* const (&starts)[Count])
{
    for (const char* start : starts)
    {
        if (name.compare(0, std::strlen(start), start) == 0)
        {
            return true;
        }
    }
    return false;
}

DrawnShader ShaderIn(uintptr_t state, uintptr_t type)
{
    const uintptr_t shader = ClientShaderInState(state);
    if (!shader)
    {
        return {};
    }
    KnownShader& known = g_known[shader];
    const uintptr_t direct3dShader = Read<uintptr_t>(shader);
    if (known.direct3dShader != direct3dShader || !direct3dShader)
    {
        char name[kLongestName] = {};
        known.direct3dShader = direct3dShader;
        known.found = NameFromTheTable(g_clientImage.Resolve(kShaderTablesRva + type * kShaderTableSize), shader, name);
        known.name = known.found ? name : "without a name";
        known.constantBytes = Read<uint16_t>(shader + kShaderConstantBytes);
        known.takesFog = known.found && (type == kVertexShaderType ? StartsWithOneOf(known.name, kFoggedVertexShaders)
                                                                   : StartsWithOneOf(known.name, kFoggedPixelShaders));
    }
    DrawnShader drawn;
    drawn.name = known.name.c_str();
    drawn.known = known.found;
    drawn.takesFog = known.takesFog;
    drawn.constantBytes = known.constantBytes;
    return drawn;
}

bool CopyConstants(uintptr_t type, void* to)
{
    __try
    {
        std::memcpy(to, g_clientImage.At<const void>(kShaderConstantsRva + type * kShaderConstantsSize),
                    kClientConstantBytes);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}
}

DrawnEffect EffectInUse()
{
    DrawnEffect effect;
    if (!g_clientImage.attached())
    {
        return effect;
    }
    effect.vertex = ShaderIn(kVertexShaderState, kVertexShaderType);
    effect.pixel = ShaderIn(kPixelShaderState, kPixelShaderType);
    effect.takesFog = effect.vertex.takesFog && effect.pixel.takesFog;
    effect.place = effect.vertex.constantBytes < kOneModelBytes    ? ModelPlace::PerModel
                   : effect.vertex.constantBytes == kOneModelBytes ? ModelPlace::Single
                                                                   : ModelPlace::Bones;
    return effect;
}

bool ReadClientConstants(float vertex[][4], float pixel[][4])
{
    return g_clientImage.attached() && CopyConstants(kVertexShaderType, vertex) &&
           CopyConstants(kPixelShaderType, pixel);
}

const char* NameOf(ModelPlace place)
{
    switch (place)
    {
    case ModelPlace::Single:
        return "one model";
    case ModelPlace::Bones:
        return "bones";
    default:
        return "many models";
    }
}
}
