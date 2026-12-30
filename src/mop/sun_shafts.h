#pragma once

#include "frame_inputs.h"

#include <d3d11.h>

namespace mop
{
struct ShaftLight
{
    float strength = 0.0f;
    float colour[3] = {};
};

struct ShaftConstants
{
    float target[4];
    float sun[4];
    float colour[4];
    float character[4];
    float characterBox[4];
    float characterHeights[4];
};

struct ShaftPasses
{
    ID3D11ShaderResourceView* depth = nullptr;
    ID3D11ShaderResourceView* scene = nullptr;
};

bool AimShafts(const FrameInputs& inputs, const ShaftLight& light, unsigned width, unsigned height,
               ShaftConstants& constants);
bool ShaftsReady(ID3D11Device* device, unsigned width, unsigned height);
bool DrawShafts(ID3D11DeviceContext* context, const ShaftPasses& passes, ShaftConstants& constants);
ID3D11ShaderResourceView* ShaftPicture();
ID3D11Buffer* ShaftConstantBuffer();
void ReleaseShafts();
}
