#pragma once

#include <d3d11.h>

namespace mop
{
struct DepthRange
{
    float nearest = 0.0f;
    float farthest = 1.0f;
};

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
using SceneFinishedFn = void (*)(ID3D11DeviceContext* context, ID3D11RenderTargetView* scene);

void OnSceneFinished(SceneFinishedFn handler);
void ExpectBackBuffer(IDXGISwapChain* swapChain);
bool SceneDepthIsClearedEarly();
bool GlowStepFollows();
bool GlowStepIsUsual();
bool FinishSceneEarly(ID3D11DeviceContext* context);
void ExpectSnapshotSize(unsigned width, unsigned height);
void SuspendDepthSelection(bool suspended);
bool DepthSelectionSuspended();
DXGI_FORMAT ShaderFormatFor(DXGI_FORMAT typeless);
ID3D11Texture2D* SceneTextureOf(ID3D11DepthStencilView* view);
void FinishDepthFrame(ID3D11DeviceContext* context);
const SceneDepthChoice* ChooseSceneDepth(unsigned width, unsigned height);
void SampleDepthRange(ID3D11DeviceContext* context);
DepthRange WorldDepthRange();
void ReleaseDepthSelection();
}
