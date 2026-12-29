#pragma once

#include <d3d11.h>

namespace mop
{
struct SceneDepthChoice
{
    ID3D11Texture2D* texture = nullptr;
    ID3D11ShaderResourceView* view = nullptr;
    unsigned width = 0;
    unsigned height = 0;
    unsigned sampleCount = 0;
    unsigned drawCount = 0;
    bool fromSnapshot = false;
};

void InstallDepthSelection(ID3D11DeviceContext* context);
void AllowDepthSnapshot(bool allowed);
const SceneDepthChoice* ChooseSceneDepth(ID3D11Device* device, unsigned width, unsigned height);
void EndDepthSelectionFrame();
void ReleaseDepthSelection();
void ReportDepthSelection();
}
