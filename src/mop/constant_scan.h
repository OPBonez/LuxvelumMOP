#pragma once

#include <d3d11.h>

#include "matrix_shapes.h"

namespace mop
{
struct FrameMatrices
{
    Matrix4 projection;
    Matrix4 view;
    Matrix4 viewProjection;
    float cameraPosition[3] = {};
    bool hasProjection = false;
    bool hasView = false;
    bool hasViewProjection = false;
    bool hasCamera = false;
    unsigned frame = 0;
};

void AllowConstantScan(bool allowed);
void InstallConstantScan(ID3D11DeviceContext* context);
void SetConstantScanAspect(float aspect);
void AdvanceConstantScan(ID3D11DeviceContext* context);
const FrameMatrices& CapturedMatrices();
}
