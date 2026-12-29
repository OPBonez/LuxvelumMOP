#pragma once

#include "dxgi_capture.h"

namespace mop
{
void EnableDepthView(bool enabled);
bool DepthViewEnabled();
bool DrawDepthView(const RenderTarget& target);
void ReleaseDepthViewResources();
void ReportDepthViewTally();
}
