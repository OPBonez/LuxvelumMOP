#pragma once

#include <d3d11.h>

namespace mop
{
enum class PictureMoment
{
    BeforeFog,
    AfterFog,
    FrameEnd
};

struct SceneCopyTally
{
    unsigned repeated = 0;
    unsigned repaired = 0;
    unsigned missed = 0;
    unsigned moved = 0;
};

void InstallSceneCopy(ID3D11DeviceContext* context);
void ExpectSceneCopySource(ID3D11Resource* backBuffer);
void SuspendSceneCopy(bool suspended);
bool SceneCopyHappened();
bool RepeatSceneCopy(ID3D11DeviceContext* context);
void RepairSceneCopy(ID3D11DeviceContext* context);
void MeasurePicture(ID3D11DeviceContext* context, PictureMoment moment);
void FinishSceneCopyFrame(ID3D11DeviceContext* context);
SceneCopyTally TakeSceneCopyTally();
void ReleaseSceneCopy();
}
