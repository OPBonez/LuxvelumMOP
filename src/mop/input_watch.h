#pragma once

namespace mop
{
void WatchValue(const char* name, float value, float tolerance);
void FinishWatchedFrame();
void ReportWatch();
}
