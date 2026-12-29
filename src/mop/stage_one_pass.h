#pragma once

#include "dxgi_capture.h"

namespace mop
{
struct StageOneSettings
{
    bool enabled = true;
    float tint[4] = {0.15f, 0.45f, 0.85f, 0.35f};
};

void ConfigureStageOnePass(const StageOneSettings& settings);
void DrawStageOnePass(const RenderTarget& target);
void ReleaseStageOneTargets();
void ReleaseStageOneResources();
}
