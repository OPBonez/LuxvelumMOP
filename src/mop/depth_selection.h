#pragma once

#include <d3d11.h>

namespace mop
{
struct SceneDepthChoice
{
    ID3D11ShaderResourceView* view = nullptr;
    unsigned width = 0;
    unsigned height = 0;
    unsigned sampleCount = 0;
    bool fromSnapshot = false;
};

void InstallDepthSelection(ID3D11DeviceContext* context);
void AllowDepthSnapshot(bool allowed);
void ExpectSnapshotSize(unsigned width, unsigned height);
void SuspendDepthSelection(bool suspended);
void FinishDepthFrame(ID3D11DeviceContext* context);
const SceneDepthChoice* ChooseSceneDepth(unsigned width, unsigned height);
void ReleaseDepthSelection();
}
