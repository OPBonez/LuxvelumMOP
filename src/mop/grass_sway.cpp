/*
 * Copyright (C) 2026 WarcraftXL
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program. If not, see <https://www.gnu.org/licenses/>.
 */

#include "grass_sway.h"

#include "client_shaders.h"
#include "depth_selection.h"
#include "vtable_hook.h"
#include "world_state.h"
#include "../log.h"

#include "shaders/mp_grass_0.h"
#include "shaders/mp_grass_1.h"
#include "shaders/mp_grass_10.h"
#include "shaders/mp_grass_11.h"
#include "shaders/mp_grass_12.h"
#include "shaders/mp_grass_13.h"
#include "shaders/mp_grass_14.h"
#include "shaders/mp_grass_15.h"
#include "shaders/mp_grass_2.h"
#include "shaders/mp_grass_3.h"
#include "shaders/mp_grass_4.h"
#include "shaders/mp_grass_5.h"
#include "shaders/mp_grass_6.h"
#include "shaders/mp_grass_7.h"
#include "shaders/mp_grass_8.h"
#include "shaders/mp_grass_9.h"
#include "shaders/mp_grass_depth_0.h"
#include "shaders/mp_grass_depth_1.h"
#include "shaders/mp_grass_depth_2.h"
#include "shaders/mp_grass_depth_3.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace mop
{
namespace
{
constexpr size_t kVSSetShaderSlot = 11;
constexpr UINT kConstantSlot = 13;
constexpr unsigned kReportFrames = 1800;
constexpr float kMostStrength = 5.0f;

constexpr float kTurn = 6.2831853f;
constexpr float kDegrees = kTurn / 360.0f;
constexpr float kWindHeading = 45.0f * kDegrees;
constexpr float kCrossHeading = 80.0f * kDegrees;
constexpr float kWindSpeed = 3.0f;
constexpr float kCrossSpeed = 3.0f * 1.37f;
constexpr float kWindAmplitude = 0.06f;
constexpr float kCrossAmplitude = 0.02f;
constexpr float kWindWavelength = 18.0f;
constexpr float kCrossWavelength = 6.5f;
constexpr float kWindLean = 0.35f;
constexpr float kPlantVariance = 0.6f;
constexpr float kPlantJitter = 1.7f / kTurn;
constexpr float kDistanceFade = 0.015f;
constexpr float kPartingRadius = 2.0f;
constexpr float kPartingPush = 0.5f;
constexpr float kPartingLeastHeight = 0.3f;
constexpr float kPartingRise = 0.5f;

struct ShaderCode
{
    const void* bytes;
    size_t size;
};

constexpr ShaderCode kDrawn[] = {
    {g_mp_grass_0, sizeof(g_mp_grass_0)},
    {g_mp_grass_1, sizeof(g_mp_grass_1)},
    {g_mp_grass_2, sizeof(g_mp_grass_2)},
    {g_mp_grass_3, sizeof(g_mp_grass_3)},
    {g_mp_grass_4, sizeof(g_mp_grass_4)},
    {g_mp_grass_5, sizeof(g_mp_grass_5)},
    {g_mp_grass_6, sizeof(g_mp_grass_6)},
    {g_mp_grass_7, sizeof(g_mp_grass_7)},
    {g_mp_grass_8, sizeof(g_mp_grass_8)},
    {g_mp_grass_9, sizeof(g_mp_grass_9)},
    {g_mp_grass_10, sizeof(g_mp_grass_10)},
    {g_mp_grass_11, sizeof(g_mp_grass_11)},
    {g_mp_grass_12, sizeof(g_mp_grass_12)},
    {g_mp_grass_13, sizeof(g_mp_grass_13)},
    {g_mp_grass_14, sizeof(g_mp_grass_14)},
    {g_mp_grass_15, sizeof(g_mp_grass_15)},
};

constexpr ShaderCode kDepthOnly[] = {
    {g_mp_grass_depth_0, sizeof(g_mp_grass_depth_0)},
    {g_mp_grass_depth_1, sizeof(g_mp_grass_depth_1)},
    {g_mp_grass_depth_2, sizeof(g_mp_grass_depth_2)},
    {g_mp_grass_depth_3, sizeof(g_mp_grass_depth_3)},
};

constexpr unsigned kDrawnCount = static_cast<unsigned>(std::size(kDrawn));
constexpr unsigned kDepthOnlyCount = static_cast<unsigned>(std::size(kDepthOnly));

struct Constants
{
    float wave[4];
    float crossWave[4];
    float time[4];
    float plant[4];
    float partingUnit[4];
    float partingShape[4];
};

using SetVertexShaderFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11VertexShader*,
                                                   ID3D11ClassInstance* const*, UINT);

GrassSettings g_settings;
SetVertexShaderFn g_realSetVertexShader = nullptr;
ID3D11Device* g_device = nullptr;
ID3D11VertexShader* g_drawn[kDrawnCount] = {};
ID3D11VertexShader* g_depthOnly[kDepthOnlyCount] = {};
ID3D11Buffer* g_buffer = nullptr;
bool g_failed = false;
bool g_shown = true;
bool g_filled = false;
bool g_grassThisFrame = false;
unsigned g_frames = 0;
unsigned g_framesWithGrass = 0;
unsigned g_replaced = 0;
unsigned g_renewals = 0;
unsigned g_drawnUses[kDrawnCount] = {};
unsigned g_depthOnlyUses[kDepthOnlyCount] = {};

template <typename T>
void SafeRelease(T*& object)
{
    if (object)
    {
        object->Release();
        object = nullptr;
    }
}

template <unsigned Count>
bool MakeShaders(ID3D11Device* device, const ShaderCode (&codes)[Count], ID3D11VertexShader* (&shaders)[Count])
{
    for (unsigned index = 0; index < Count; ++index)
    {
        SafeRelease(shaders[index]);
        if (FAILED(device->CreateVertexShader(codes[index].bytes, codes[index].size, nullptr, &shaders[index])))
        {
            return false;
        }
    }
    return true;
}

bool EnsureResources(ID3D11DeviceContext* context)
{
    ID3D11Device* device = nullptr;
    context->GetDevice(&device);
    device->Release();
    if (device == g_device)
    {
        return !g_failed;
    }
    g_device = device;
    SafeRelease(g_buffer);
    D3D11_BUFFER_DESC shape = {};
    shape.ByteWidth = sizeof(Constants);
    shape.Usage = D3D11_USAGE_DEFAULT;
    shape.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    g_failed = FAILED(device->CreateBuffer(&shape, nullptr, &g_buffer)) || !MakeShaders(device, kDrawn, g_drawn) ||
               !MakeShaders(device, kDepthOnly, g_depthOnly);
    if (g_failed)
    {
        VF_LOG_ERROR("mop: the shaders for the grass could not be made, the game's own stay");
    }
    else
    {
        VF_LOG_INFO("mop: the grass sways in our wind, strength %.2f, parting %s", g_settings.strength,
                    g_settings.parting ? "on" : "off");
    }
    return !g_failed;
}

double Seconds()
{
    LARGE_INTEGER frequency;
    LARGE_INTEGER now;
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&now);
    return static_cast<double>(now.QuadPart) / static_cast<double>(frequency.QuadPart);
}

float WaveOffset(double seconds, float speed, float wavelength)
{
    const double turns = seconds * speed / wavelength;
    return static_cast<float>(std::ceil(turns) - turns);
}

void SetWave(float (&wave)[4], float heading, float amplitude, float wavelength)
{
    wave[0] = std::cos(heading) * amplitude * g_settings.strength;
    wave[1] = std::sin(heading) * amplitude * g_settings.strength;
    wave[2] = std::cos(heading) / wavelength;
    wave[3] = std::sin(heading) / wavelength;
}

void SetParting(Constants& constants)
{
    float character[3];
    float camera[3];
    float direction[3];
    constants.partingShape[1] = 1.0f / kPartingRadius;
    constants.partingShape[2] = kPartingLeastHeight;
    constants.partingShape[3] = 1.0f / kPartingRise;
    if (!g_settings.parting || !ReadOwnCharacter(character) || !ReadClientCamera(camera, direction))
    {
        return;
    }
    for (int axis = 0; axis < 3; ++axis)
    {
        constants.partingUnit[axis] = character[axis] - camera[axis];
    }
    constants.partingShape[0] = kPartingPush;
}

void FillConstants(ID3D11DeviceContext* context)
{
    const double seconds = Seconds();
    Constants constants = {};
    SetWave(constants.wave, kWindHeading, kWindAmplitude, kWindWavelength);
    SetWave(constants.crossWave, kCrossHeading, kCrossAmplitude, kCrossWavelength);
    constants.time[0] = WaveOffset(seconds, kWindSpeed, kWindWavelength);
    constants.time[1] = WaveOffset(seconds, kCrossSpeed, kCrossWavelength);
    constants.time[2] = kWindLean;
    constants.plant[0] = 1.0f - kPlantVariance * 0.5f;
    constants.plant[1] = kPlantVariance;
    constants.plant[2] = kPlantJitter;
    constants.plant[3] = kDistanceFade;
    SetParting(constants);
    context->UpdateSubresource(g_buffer, 0, nullptr, &constants, 0, 0);
}

ID3D11VertexShader* ReplacementFor(const GrassShaderChoice& choice)
{
    if (choice.kind == GrassShader::Drawn && choice.variant < kDrawnCount)
    {
        ++g_drawnUses[choice.variant];
        return g_drawn[choice.variant];
    }
    if (choice.kind == GrassShader::DepthOnly && choice.variant < kDepthOnlyCount)
    {
        ++g_depthOnlyUses[choice.variant];
        return g_depthOnly[choice.variant];
    }
    return nullptr;
}

void STDMETHODCALLTYPE SetVertexShaderWrapper(ID3D11DeviceContext* context, ID3D11VertexShader* shader,
                                              ID3D11ClassInstance* const* instances, UINT instanceCount)
{
    const SetVertexShaderFn real = g_realSetVertexShader;
    const GrassShaderChoice choice = DepthSelectionSuspended() ? GrassShaderChoice{} : GrassShaderInUse(shader);
    if (choice.kind == GrassShader::None)
    {
        real(context, shader, instances, instanceCount);
        return;
    }
    g_grassThisFrame = true;
    ID3D11VertexShader* replacement = EnsureResources(context) && g_shown ? ReplacementFor(choice) : nullptr;
    if (!replacement)
    {
        real(context, shader, instances, instanceCount);
        return;
    }
    if (!g_filled)
    {
        FillConstants(context);
        g_filled = true;
    }
    ++g_replaced;
    real(context, replacement, nullptr, 0);
    context->VSSetConstantBuffers(kConstantSlot, 1, &g_buffer);
}

template <unsigned Count>
void TakeUses(const char* name, unsigned (&uses)[Count], std::string& text)
{
    for (unsigned variant = 0; variant < Count; ++variant)
    {
        if (uses[variant] > 0)
        {
            char one[64];
            std::snprintf(one, sizeof(one), " %s %u: %u,", name, variant, uses[variant]);
            text += one;
            uses[variant] = 0;
        }
    }
}

void Report()
{
    std::string uses;
    TakeUses("drawn", g_drawnUses, uses);
    TakeUses("depth only", g_depthOnlyUses, uses);
    VF_LOG_INFO("mop: grass in %u of %u frames, shader hook renewed %u time(s), %u time(s) replaced;%s",
                g_framesWithGrass, g_frames, g_renewals, g_replaced, uses.empty() ? " none" : uses.c_str());
    g_frames = 0;
    g_framesWithGrass = 0;
    g_replaced = 0;
    g_renewals = 0;
}
}

void ConfigureGrassSway(const GrassSettings& settings)
{
    g_settings = settings;
    g_settings.strength = std::clamp(settings.strength, 0.0f, kMostStrength);
}

void InstallGrassSway(ID3D11DeviceContext* context)
{
    void* original = reinterpret_cast<void*>(g_realSetVertexShader);
    if (g_settings.wind && context &&
        RenewVtableSlot(context, kVSSetShaderSlot, reinterpret_cast<void*>(&SetVertexShaderWrapper), original))
    {
        g_realSetVertexShader = reinterpret_cast<SetVertexShaderFn>(original);
        ++g_renewals;
    }
}

void SwitchGrassSway()
{
    g_shown = !g_shown;
    VF_LOG_INFO("mop: %s with Ctrl+F4", g_shown ? "the grass sways in our wind" : "the game's own grass");
}

void FinishGrassFrame(ID3D11DeviceContext* context)
{
    if (!g_settings.wind)
    {
        return;
    }
    InstallGrassSway(context);
    g_filled = false;
    ++g_frames;
    if (g_grassThisFrame)
    {
        ++g_framesWithGrass;
        g_grassThisFrame = false;
    }
    if (g_frames >= kReportFrames)
    {
        Report();
    }
}
}
