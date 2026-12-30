#pragma once

namespace mop
{
struct Matrix4
{
    float m[16] = {};
};

enum class MatrixShape
{
    None,
    Projection,
    View,
    ViewProjection,
};

bool LooksLikeProjection(const Matrix4& candidate);
bool LooksLikeView(const Matrix4& candidate);
bool LooksLikeViewProjection(const Matrix4& candidate);
MatrixShape ClassifyMatrix(const Matrix4& candidate);
bool CameraFromView(const Matrix4& view, float outPosition[3]);
bool HasRotationRows(const float rows[12]);
bool IsIdentityRotation(const float rows[12]);
bool TurnsWorldLeftHanded(const float rows[12]);
bool CameraFromColumnView(const float rows[12], float outPosition[3]);
const char* MatrixShapeName(MatrixShape shape);
}
