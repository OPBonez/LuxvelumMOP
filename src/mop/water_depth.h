#pragma once

#include <d3d11.h>

namespace mop
{
struct WaterDepthTally
{
    unsigned framesDrawn = 0;
    unsigned framesMerged = 0;
    unsigned refusals = 0;
};

void BeginWaterDraw(ID3D11DeviceContext* context);
void EndWaterDraws(ID3D11DeviceContext* context);
ID3D11ShaderResourceView* SceneDepthWithWater(ID3D11DeviceContext* context, ID3D11ShaderResourceView* sceneDepth);
void FinishWaterDepthFrame();
WaterDepthTally TakeWaterDepthTally();
void ReleaseWaterDepth();
}
