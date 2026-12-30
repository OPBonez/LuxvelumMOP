#include "matrix_shapes.h"

#include <cmath>

namespace mop
{
namespace
{
constexpr float kZeroTolerance = 1.0e-4f;
constexpr float kUnitTolerance = 2.0e-3f;
constexpr float kWorldLimit = 64000.0f;

bool IsFinite(const Matrix4& candidate)
{
    for (float value : candidate.m)
    {
        if (!std::isfinite(value) || std::fabs(value) > 1.0e9f)
        {
            return false;
        }
    }
    return true;
}

bool NearZero(float value)
{
    return std::fabs(value) < kZeroTolerance;
}

bool NearOne(float value)
{
    return std::fabs(std::fabs(value) - 1.0f) < kUnitTolerance;
}

float RowLength(const Matrix4& candidate, int row)
{
    const float x = candidate.m[row * 4 + 0];
    const float y = candidate.m[row * 4 + 1];
    const float z = candidate.m[row * 4 + 2];
    return std::sqrt(x * x + y * y + z * z);
}

float RowDot(const Matrix4& candidate, int a, int b)
{
    return candidate.m[a * 4 + 0] * candidate.m[b * 4 + 0] + candidate.m[a * 4 + 1] * candidate.m[b * 4 + 1] +
           candidate.m[a * 4 + 2] * candidate.m[b * 4 + 2];
}
}

bool LooksLikeProjection(const Matrix4& candidate)
{
    if (!IsFinite(candidate) || !NearZero(candidate.m[15]))
    {
        return false;
    }

    const bool rowVector = NearOne(candidate.m[11]) && !NearZero(candidate.m[14]);
    const bool columnVector = NearOne(candidate.m[14]) && !NearZero(candidate.m[11]);
    if (!rowVector && !columnVector)
    {
        return false;
    }

    if (std::fabs(candidate.m[0]) < 0.1f || std::fabs(candidate.m[5]) < 0.1f)
    {
        return false;
    }

    const int offDiagonal[] = {1, 2, 3, 4, 6, 7, 8, 9, 12, 13};
    int zeros = 0;
    for (int index : offDiagonal)
    {
        if (NearZero(candidate.m[index]))
        {
            ++zeros;
        }
    }
    return zeros >= 9;
}

bool LooksLikeView(const Matrix4& candidate)
{
    if (!IsFinite(candidate))
    {
        return false;
    }

    for (int row = 0; row < 3; ++row)
    {
        if (!NearOne(RowLength(candidate, row)))
        {
            return false;
        }
    }
    if (std::fabs(RowDot(candidate, 0, 1)) > kUnitTolerance ||
        std::fabs(RowDot(candidate, 0, 2)) > kUnitTolerance ||
        std::fabs(RowDot(candidate, 1, 2)) > kUnitTolerance)
    {
        return false;
    }
    return NearOne(candidate.m[15]) || NearZero(candidate.m[3]);
}

bool LooksLikeViewProjection(const Matrix4& candidate)
{
    if (!IsFinite(candidate) || LooksLikeProjection(candidate) || LooksLikeView(candidate))
    {
        return false;
    }
    if (!NearZero(candidate.m[15]))
    {
        return false;
    }

    int nonZeroRows = 0;
    for (int row = 0; row < 3; ++row)
    {
        if (RowLength(candidate, row) > kZeroTolerance)
        {
            ++nonZeroRows;
        }
    }
    if (nonZeroRows < 3)
    {
        return false;
    }

    const float translation = std::fabs(candidate.m[12]) + std::fabs(candidate.m[13]) + std::fabs(candidate.m[14]);
    return translation > 1.0f;
}

MatrixShape ClassifyMatrix(const Matrix4& candidate)
{
    if (LooksLikeProjection(candidate))
    {
        return MatrixShape::Projection;
    }
    if (LooksLikeView(candidate))
    {
        return MatrixShape::View;
    }
    if (LooksLikeViewProjection(candidate))
    {
        return MatrixShape::ViewProjection;
    }
    return MatrixShape::None;
}

bool CameraFromView(const Matrix4& view, float outPosition[3])
{
    if (!LooksLikeView(view))
    {
        return false;
    }

    const float tx = view.m[12];
    const float ty = view.m[13];
    const float tz = view.m[14];

    for (int axis = 0; axis < 3; ++axis)
    {
        outPosition[axis] = -(tx * view.m[0 * 4 + axis] + ty * view.m[1 * 4 + axis] + tz * view.m[2 * 4 + axis]);
        if (!std::isfinite(outPosition[axis]) || std::fabs(outPosition[axis]) > kWorldLimit)
        {
            return false;
        }
    }
    return true;
}

bool HasRotationRows(const float rows[12])
{
    for (int index = 0; index < 12; ++index)
    {
        if (!std::isfinite(rows[index]) || std::fabs(rows[index]) > kWorldLimit)
        {
            return false;
        }
    }
    for (int row = 0; row < 3; ++row)
    {
        for (int other = row; other < 3; ++other)
        {
            const float* a = rows + row * 4;
            const float* b = rows + other * 4;
            const float dot = a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
            if (std::fabs(dot - (row == other ? 1.0f : 0.0f)) > kUnitTolerance)
            {
                return false;
            }
        }
    }
    return true;
}

bool IsIdentityRotation(const float rows[12])
{
    return std::fabs(rows[0] - 1.0f) < kUnitTolerance && std::fabs(rows[5] - 1.0f) < kUnitTolerance &&
           std::fabs(rows[10] - 1.0f) < kUnitTolerance;
}

bool TurnsWorldLeftHanded(const float rows[12])
{
    return rows[0] * (rows[5] * rows[10] - rows[6] * rows[9]) - rows[1] * (rows[4] * rows[10] - rows[6] * rows[8]) +
               rows[2] * (rows[4] * rows[9] - rows[5] * rows[8]) <
           0.0f;
}

bool CameraFromColumnView(const float rows[12], float outPosition[3])
{
    if (!HasRotationRows(rows))
    {
        return false;
    }
    for (int axis = 0; axis < 3; ++axis)
    {
        outPosition[axis] = -(rows[3] * rows[axis] + rows[7] * rows[4 + axis] + rows[11] * rows[8 + axis]);
    }
    return true;
}

const char* MatrixShapeName(MatrixShape shape)
{
    switch (shape)
    {
    case MatrixShape::Projection: return "projection";
    case MatrixShape::View: return "view";
    case MatrixShape::ViewProjection: return "view-projection";
    default: return "none";
    }
}
}
