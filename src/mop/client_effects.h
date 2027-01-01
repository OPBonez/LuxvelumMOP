#pragma once

#include <cstdint>

namespace mop
{
constexpr unsigned kClientConstantBytes = 4096;
constexpr unsigned kClientConstantRows = kClientConstantBytes / 16;

enum class ModelPlace
{
    PerModel,
    Single,
    Bones
};

struct DrawnShader
{
    const char* name = "";
    bool known = false;
    bool takesFog = false;
    unsigned constantBytes = 0;
};

struct DrawnEffect
{
    DrawnShader vertex;
    DrawnShader pixel;
    ModelPlace place = ModelPlace::PerModel;
    bool takesFog = false;
};

DrawnEffect EffectInUse();
bool ReadClientConstants(float vertex[][4], float pixel[][4]);
const char* NameOf(ModelPlace place);
}
