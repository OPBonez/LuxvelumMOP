#include "effect_line.h"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace mop
{
namespace
{
constexpr int kColumns = 5;
constexpr int kRows = 3;
constexpr int kDepths = 16;
constexpr int kPiecesPerDepth = 2;
constexpr float kCentreWeight = 1.5f;
constexpr float kMeanBank = 0.5f;
constexpr float kDistanceBias = 1.0e-6f;
constexpr float kDisplayGamma = 2.2f;
constexpr float kHighlightKnee = 0.8f;
constexpr float kLeastSpan = 1.0e-4f;
constexpr float kLeastOpacity = 0.002f;
constexpr float kFittedFrom = 0.03f;
constexpr float kLeastModelDepth = 1.0f;
constexpr float kLeastShown = 1.0e-3f;
constexpr float kPowers[] = {1.0f, 2.0f, 4.0f, 8.0f, -8.0f, -4.0f, -2.0f, -1.0f, -0.5f};

struct FogSample
{
    float light[3];
    float transmittance;
};

struct ScreenFog
{
    float shown;
    float colour[3];
};

float g_farthest = 0.0f;
float g_glow = 0.0f;
float g_lens[2] = {1.0f, 1.0f};
FogSample g_samples[kRows][kColumns][kDepths + 1];
EffectFogLine g_across;

float Phase(float g, float cosine)
{
    const float ratio = (1.0f - g) / std::sqrt(std::max(1.0f + g * g - 2.0f * g * cosine, 1.0e-6f));
    return ratio * ratio * ratio;
}

float HeightProfile(const ZoneLayer& layer, float height)
{
    return std::min(std::exp((layer.upperHeight - height) * layer.upperFalloff), 1.0f) *
           std::min(std::exp((height - layer.lowerHeight) * layer.lowerFalloff), 1.0f);
}

float DistanceCurve(const ZoneLayer& layer, float distance, float maxDistance)
{
    const float share = std::clamp(std::max(distance - layer.start, 0.0f) / maxDistance, 0.0f, 1.0f);
    return 1.0f + layer.strength * std::pow(share + kDistanceBias, layer.exponent);
}

float DepthOf(int index)
{
    const float share = static_cast<float>(index) / static_cast<float>(kDepths);
    return g_farthest * share * share;
}

float AcrossOf(int column)
{
    return 2.0f * static_cast<float>(column) / static_cast<float>(kColumns - 1) - 1.0f;
}

float UpOf(int row)
{
    return 2.0f * static_cast<float>(row) / static_cast<float>(kRows - 1) - 1.0f;
}

void MarchRay(const FogConstants& fog, const ZoneFog& zone, const float* ray, FogSample* samples)
{
    const float length = std::sqrt(ray[0] * ray[0] + ray[1] * ray[1] + ray[2] * ray[2]);
    const float cosine = std::clamp(
        (ray[0] * fog.light[0] + ray[1] * fog.light[1] + ray[2] * fog.light[2]) / length, -1.0f, 1.0f);
    const float rise = ray[2] / length;
    float source[kMostZoneLayers][3] = {};
    float bank[kMostZoneLayers] = {};
    for (int index = 0; index < zone.layerCount; ++index)
    {
        const ZoneLayer& layer = zone.layers[index];
        const float phase = Phase(layer.g, cosine);
        bank[index] = 1.0f + (kMeanBank - 1.0f) * zone.banks[index].presence;
        for (int channel = 0; channel < 3; ++channel)
        {
            const float fade = zone.banks[index].fade[channel];
            source[index][channel] =
                layer.diffuse[channel] * phase + fade + (layer.emissive[channel] - fade) * bank[index];
        }
    }
    FogSample now = {{0.0f, 0.0f, 0.0f}, 1.0f};
    samples[0] = now;
    for (int depth = 1; depth <= kDepths; ++depth)
    {
        const float from = DepthOf(depth - 1) * length;
        const float piece = (DepthOf(depth) * length - from) / static_cast<float>(kPiecesPerDepth);
        for (int step = 0; step < kPiecesPerDepth; ++step)
        {
            const float end = from + piece * static_cast<float>(step + 1);
            float light[3] = {};
            float thickness = 0.0f;
            for (int index = 0; index < zone.layerCount; ++index)
            {
                const ZoneLayer& layer = zone.layers[index];
                const float shown = end - std::max(end - piece, layer.start);
                if (shown <= 0.0f)
                {
                    continue;
                }
                const float middle = end - shown * 0.5f;
                const float passed = layer.density * bank[index] * DistanceCurve(layer, middle, zone.maxDistance) *
                                     HeightProfile(layer, fog.camera[2] + rise * middle) * shown;
                thickness += passed;
                for (int channel = 0; channel < 3; ++channel)
                {
                    light[channel] += source[index][channel] * passed;
                }
            }
            const float opacity = 1.0f - std::exp(-thickness);
            for (int channel = 0; channel < 3; ++channel)
            {
                now.light[channel] += now.transmittance * light[channel] * opacity / std::max(thickness, 1.0e-9f);
            }
            now.transmittance *= 1.0f - opacity;
        }
        samples[depth] = now;
    }
}

float RollOff(float colour, float knee)
{
    const float span = std::max(1.0f - knee, kLeastSpan);
    return colour <= knee ? colour : knee + span * (1.0f - std::exp(-(colour - knee) / span));
}

float OnScreen(float scene, float light, float transmittance)
{
    const float lit = RollOff(scene * transmittance + light, std::max(kHighlightKnee, scene));
    const float shown = std::pow(std::max(lit, 0.0f), 1.0f / kDisplayGamma);
    const float dimmed = 2.0f * shown / (1.0f + std::sqrt(1.0f + 4.0f * g_glow * shown));
    return shown + (dimmed - shown) * (1.0f - transmittance);
}

ScreenFog AsDrawnOnTheScreen(const FogSample& sample)
{
    ScreenFog fog = {};
    float overBlack[3];
    for (int channel = 0; channel < 3; ++channel)
    {
        overBlack[channel] = OnScreen(0.0f, sample.light[channel], sample.transmittance);
        fog.shown += (OnScreen(1.0f, sample.light[channel], sample.transmittance) - overBlack[channel]) / 3.0f;
    }
    fog.shown = std::clamp(fog.shown, 0.0f, 1.0f);
    for (int channel = 0; channel < 3; ++channel)
    {
        fog.colour[channel] = std::min(overBlack[channel] / std::max(1.0f - fog.shown, kLeastOpacity), 1.0f);
    }
    return fog;
}

float CurveAt(const float* curve, float depth)
{
    const float base = depth * curve[0] + curve[1];
    if (base <= 0.0f)
    {
        return curve[2] > 0.0f ? 0.0f : 1.0f;
    }
    return std::min(std::pow(base, curve[2]), 1.0f);
}

bool FitCurve(const float* shown, float power, float* curve)
{
    float weights = 0.0f;
    float depths = 0.0f;
    float values = 0.0f;
    float squares = 0.0f;
    float products = 0.0f;
    for (int index = 0; index <= kDepths; ++index)
    {
        if (shown[index] < kFittedFrom && index > 2)
        {
            break;
        }
        const float kept = std::max(shown[index], kLeastShown);
        const float value = std::pow(kept, 1.0f / power);
        const float steepness = power * kept / value;
        const float weight = steepness * steepness;
        const float depth = DepthOf(index);
        weights += weight;
        depths += weight * depth;
        values += weight * value;
        squares += weight * depth * depth;
        products += weight * depth * value;
    }
    const float spread = weights * squares - depths * depths;
    if (!(spread > 0.0f))
    {
        return false;
    }
    curve[0] = (weights * products - depths * values) / spread;
    curve[1] = (values - curve[0] * depths) / weights;
    curve[2] = power;
    curve[3] = 0.0f;
    return curve[0] * power < 0.0f;
}

EffectFogLine FitAcross()
{
    float shown[kDepths + 1] = {};
    float colour[3] = {};
    float colourWeight = 0.0f;
    float weights = 0.0f;
    for (int row = 0; row < kRows; ++row)
    {
        for (int column = 0; column < kColumns; ++column)
        {
            const float across = AcrossOf(column);
            const float up = UpOf(row);
            const float weight = std::exp(-kCentreWeight * (across * across + up * up));
            weights += weight;
            for (int depth = 0; depth <= kDepths; ++depth)
            {
                const ScreenFog fog = AsDrawnOnTheScreen(g_samples[row][column][depth]);
                const float seen = weight * (1.0f - fog.shown) * (fog.shown + kLeastOpacity);
                shown[depth] += weight * fog.shown;
                colourWeight += seen;
                for (int channel = 0; channel < 3; ++channel)
                {
                    colour[channel] += seen * fog.colour[channel];
                }
            }
        }
    }
    for (float& value : shown)
    {
        value /= weights;
    }
    EffectFogLine line;
    if (shown[kDepths] > 1.0f - kLeastOpacity || colourWeight <= 0.0f)
    {
        return line;
    }
    float leastError = 0.0f;
    for (const float power : kPowers)
    {
        float curve[4];
        if (!FitCurve(shown, power, curve))
        {
            continue;
        }
        float error = 0.0f;
        for (int depth = 0; depth <= kDepths; ++depth)
        {
            error = std::max(error, std::fabs(CurveAt(curve, DepthOf(depth)) - shown[depth]));
        }
        if (!line.fogs || error < leastError)
        {
            leastError = error;
            line.fogs = true;
            std::copy(std::begin(curve), std::end(curve), line.curve);
        }
    }
    for (int channel = 0; channel < 3; ++channel)
    {
        line.colour[channel] = colour[channel] / colourWeight;
    }
    return line;
}

FogSample Between(const FogSample& first, const FogSample& second, float share)
{
    FogSample sample;
    for (int channel = 0; channel < 3; ++channel)
    {
        sample.light[channel] = first.light[channel] + (second.light[channel] - first.light[channel]) * share;
    }
    sample.transmittance = first.transmittance + (second.transmittance - first.transmittance) * share;
    return sample;
}

FogSample SampleTo(float across, float up, float depth)
{
    const float column = (std::clamp(across, -1.0f, 1.0f) + 1.0f) * 0.5f * static_cast<float>(kColumns - 1);
    const float row = (std::clamp(up, -1.0f, 1.0f) + 1.0f) * 0.5f * static_cast<float>(kRows - 1);
    const float place = std::sqrt(std::clamp(depth / g_farthest, 0.0f, 1.0f)) * static_cast<float>(kDepths);
    const int left = std::min(static_cast<int>(column), kColumns - 2);
    const int low = std::min(static_cast<int>(row), kRows - 2);
    const int nearer = std::min(static_cast<int>(place), kDepths - 1);
    const float alongColumn = column - static_cast<float>(left);
    const float from = DepthOf(nearer);
    const float alongDepth = std::clamp((depth - from) / (DepthOf(nearer + 1) - from), 0.0f, 1.0f);
    FogSample rows[2];
    for (int index = 0; index < 2; ++index)
    {
        const auto& line = g_samples[low + index];
        rows[index] = Between(Between(line[left][nearer], line[left][nearer + 1], alongDepth),
                              Between(line[left + 1][nearer], line[left + 1][nearer + 1], alongDepth), alongColumn);
    }
    return Between(rows[0], rows[1], row - static_cast<float>(low));
}
}

void MeasureFogForEffects(const FogConstants& fog, const ZoneFog& zone)
{
    g_farthest = std::min(fog.ground[1], zone.maxDistance);
    g_glow = zone.glow;
    g_lens[0] = fog.projection[0];
    g_lens[1] = fog.projection[1];
    for (int row = 0; row < kRows; ++row)
    {
        for (int column = 0; column < kColumns; ++column)
        {
            float ray[3];
            for (int axis = 0; axis < 3; ++axis)
            {
                ray[axis] = fog.right[axis] * (AcrossOf(column) / g_lens[0]) +
                            fog.up[axis] * (UpOf(row) / g_lens[1]) + fog.forward[axis];
            }
            MarchRay(fog, zone, ray, g_samples[row][column]);
        }
    }
    g_across = FitAcross();
}

const EffectFogLine& LineAcrossTheScreen()
{
    return g_across;
}

EffectFogLine LineToModel(const float place[3])
{
    const float depth = place[2];
    if (!g_across.fogs || !(depth >= kLeastModelDepth) || !(depth <= g_farthest))
    {
        return g_across;
    }
    const ScreenFog fog = AsDrawnOnTheScreen(
        SampleTo(place[0] * g_lens[0] / depth, place[1] * g_lens[1] / depth, depth));
    EffectFogLine line;
    if (fog.shown > 1.0f - kLeastOpacity)
    {
        return line;
    }
    line.fogs = true;
    line.curve[2] = g_across.curve[2];
    line.curve[0] = (std::pow(std::max(fog.shown, kLeastShown), 1.0f / line.curve[2]) - 1.0f) / depth;
    std::copy(std::begin(fog.colour), std::end(fog.colour), line.colour);
    return line;
}
}
