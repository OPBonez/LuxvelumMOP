#pragma once

#include <d3d11.h>

namespace mop
{
using WorldFinishedFn = void (*)(ID3D11DeviceContext* context, ID3D11RenderTargetView* scene);

void OnWorldFinished(WorldFinishedFn handler);
bool AwaitingInterface();
void AwaitInterface(ID3D11DeviceContext* context, ID3D11RenderTargetView* scene);
void KeepAwaitingInterface(ID3D11DeviceContext* context);
void FinishInterfaceFrame(ID3D11DeviceContext* context);
void ForgetInterface();
}
