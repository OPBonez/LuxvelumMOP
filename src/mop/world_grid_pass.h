#pragma once

#include "dxgi_capture.h"

namespace mop
{
void EnableWorldGrid(bool enabled);
bool WorldGridEnabled();
void DrawWorldGrid(const RenderTarget& target);
void ReleaseWorldGridTargets();
}
