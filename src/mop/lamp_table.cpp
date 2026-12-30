#include "lamp_table.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace mop
{
namespace
{
constexpr int kColumnCells = 128;
constexpr int kRowCells = 64;
constexpr UINT kColumns = 2 * kColumnCells + 1;
constexpr UINT kRows = kRowCells + 1;
constexpr int kPartsPerCell = 8;
constexpr double kTableYards = 200.0;
constexpr double kLeastDistance = 1.0e-3;
constexpr double kMostUnorm = 65535.0;

struct Held
{
    double light;
    double moment;
};

struct Texel
{
    UINT16 light;
    UINT16 moment;
};

double LightAt(double along, double beside, double g)
{
    const double apart = std::sqrt(along * along + beside * beside);
    const double falloff =
        1.0 / std::max(kLampFalloff[0] + kLampFalloff[1] * apart + kLampFalloff[2] * apart * apart, 1.0);
    const double cosine = -along / std::max(apart, kLeastDistance);
    const double ratio = (1.0 - g) / std::sqrt(1.0 + g * g - 2.0 * g * cosine);
    return falloff * ratio * ratio * ratio;
}

double ColumnYards(int column)
{
    const double share = static_cast<double>(column - kColumnCells) / kColumnCells;
    return kTableYards * share * std::fabs(share);
}

std::vector<Held> SumLight(double g)
{
    std::vector<Held> sums(kColumns * kRows);
    for (UINT row = 0; row < kRows; ++row)
    {
        const double share = static_cast<double>(row) / kRowCells;
        const double beside = kTableYards * share * share;
        Held sum = {};
        for (UINT column = 1; column < kColumns; ++column)
        {
            const double from = ColumnYards(static_cast<int>(column) - 1);
            const double part = (ColumnYards(static_cast<int>(column)) - from) / kPartsPerCell;
            for (int index = 0; index < kPartsPerCell; ++index)
            {
                const double along = from + (index + 0.5) * part;
                const double light = LightAt(along, beside, g) * part;
                sum.light += light;
                sum.moment += light * along;
            }
            sums[row * kColumns + column] = sum;
        }
    }
    return sums;
}

UINT16 Packed(double share)
{
    return static_cast<UINT16>(std::clamp(share, 0.0, 1.0) * kMostUnorm + 0.5);
}
}

bool CreateLampTable(ID3D11Device* device, float phase, LampTable& table)
{
    ReleaseLampTable(table);
    const std::vector<Held> sums = SumLight(phase);
    Held least = {};
    Held most = {};
    for (const Held& sum : sums)
    {
        most.light = std::max(most.light, sum.light);
        least.moment = std::min(least.moment, sum.moment);
        most.moment = std::max(most.moment, sum.moment);
    }
    const double momentRange = most.moment - least.moment;
    std::vector<Texel> texels;
    for (const Held& sum : sums)
    {
        texels.push_back({Packed(sum.light / most.light), Packed((sum.moment - least.moment) / momentRange)});
    }
    D3D11_TEXTURE2D_DESC shape = {};
    shape.Width = kColumns;
    shape.Height = kRows;
    shape.MipLevels = 1;
    shape.ArraySize = 1;
    shape.Format = DXGI_FORMAT_R16G16_UNORM;
    shape.SampleDesc.Count = 1;
    shape.Usage = D3D11_USAGE_IMMUTABLE;
    shape.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    const D3D11_SUBRESOURCE_DATA data = {texels.data(), kColumns * sizeof(Texel), 0};
    ID3D11Texture2D* texture = nullptr;
    if (SUCCEEDED(device->CreateTexture2D(&shape, &data, &texture)))
    {
        device->CreateShaderResourceView(texture, nullptr, &table.view);
        texture->Release();
    }
    table.phase = phase;
    table.mostLight = static_cast<float>(most.light);
    table.leastMoment = static_cast<float>(least.moment);
    table.momentRange = static_cast<float>(momentRange);
    return table.view != nullptr;
}

void ReleaseLampTable(LampTable& table)
{
    if (table.view)
    {
        table.view->Release();
    }
    table = {};
}
}
