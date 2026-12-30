#pragma once

#include "depth_selection.h"
#include "frame_inputs.h"

namespace mop
{
void BeginGroundSample(const FrameInputs& inputs, const DepthRange& range);
void AddGroundTexel(float depth, float across, float down);
void EndGroundSample();
float GroundLevel(float cameraHeight, float seconds);
}
