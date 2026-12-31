#pragma once

#include <d3d11.h>

namespace mop
{
struct WorldGradeSettings
{
    float curve = 0.0f;
    float brightness = 0.5f;
    float contrast = 0.5f;
    float gamma = 1.0f;
};

void ConfigureWorldGrade(const WorldGradeSettings& settings);
void UpdateWorldGrade(const WorldGradeSettings& settings);
void DrawWorldGrade(ID3D11DeviceContext* context, ID3D11RenderTargetView* scene);
void SwitchWorldGrade();
bool WorldGradeShown();
void ReleaseWorldGrade();
}
