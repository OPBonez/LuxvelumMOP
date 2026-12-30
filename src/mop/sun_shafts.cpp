#include "sun_shafts.h"

#include "world_state.h"
#include "../log.h"

#include "shaders/mp_ray_blur.h"
#include "shaders/mp_ray_mask.h"
#include "shaders/mp_ray_shafts.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace mop
{
namespace
{
constexpr unsigned kRayScale = 4;
constexpr float kBlurStep = 0.075f;
constexpr float kBlurTaps = 8.0f;
constexpr float kLeastStrength = 0.005f;
constexpr float kFadeEnd = 1.6f;
constexpr float kLeastForward = 0.05f;
constexpr float kCharacterReach = 3.0f;
constexpr float kCharacterBelow = 0.5f;
constexpr float kCharacterAbove = 5.0f;
constexpr float kGroundAtTheFeet = 0.1f;
constexpr float kGroundRise = 0.6f;
constexpr float kGroundFade = 0.3f;
constexpr float kFarthestCharacter = 100.0f;
constexpr float kCameraClearance = 0.25f;
constexpr float kLeastReach = 0.75f;
constexpr float kLeastCornerDepth = 0.25f;
constexpr int kCorners = 8;
constexpr ULONGLONG kReportSpacingMs = 5000;

struct Target
{
    ID3D11Texture2D* texture = nullptr;
    ID3D11RenderTargetView* target = nullptr;
    ID3D11ShaderResourceView* view = nullptr;
};

struct OnScreen
{
    float uv[2];
    float ndc[2];
    float forward;
};

ID3D11Device* g_device = nullptr;
ID3D11PixelShader* g_mask = nullptr;
ID3D11PixelShader* g_blur = nullptr;
ID3D11PixelShader* g_shafts = nullptr;
ID3D11Buffer* g_constants = nullptr;
Target g_rays[2];
Target g_open[2];
unsigned g_width = 0;
unsigned g_height = 0;
bool g_failed = false;
ULONGLONG g_nextReport = 0;

template <typename T>
void SafeRelease(T*& object)
{
    if (object)
    {
        object->Release();
        object = nullptr;
    }
}

void ReleaseTarget(Target& target)
{
    SafeRelease(target.view);
    SafeRelease(target.target);
    SafeRelease(target.texture);
}

void ReleaseTargets()
{
    for (int index = 0; index < 2; ++index)
    {
        ReleaseTarget(g_rays[index]);
        ReleaseTarget(g_open[index]);
    }
    g_width = 0;
    g_height = 0;
}

bool CreateTarget(DXGI_FORMAT format, unsigned width, unsigned height, Target& target)
{
    D3D11_TEXTURE2D_DESC shape = {};
    shape.Width = width;
    shape.Height = height;
    shape.MipLevels = 1;
    shape.ArraySize = 1;
    shape.Format = format;
    shape.SampleDesc.Count = 1;
    shape.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    return SUCCEEDED(g_device->CreateTexture2D(&shape, nullptr, &target.texture)) &&
           SUCCEEDED(g_device->CreateRenderTargetView(target.texture, nullptr, &target.target)) &&
           SUCCEEDED(g_device->CreateShaderResourceView(target.texture, nullptr, &target.view));
}

bool CreateTargets(unsigned width, unsigned height)
{
    ReleaseTargets();
    for (int index = 0; index < 2; ++index)
    {
        if (!CreateTarget(DXGI_FORMAT_R16G16B16A16_FLOAT, width, height, g_rays[index]) ||
            !CreateTarget(DXGI_FORMAT_R16G16_FLOAT, width, height, g_open[index]))
        {
            return false;
        }
    }
    g_width = width;
    g_height = height;
    return true;
}

bool CreateShaders()
{
    D3D11_BUFFER_DESC constants = {};
    constants.ByteWidth = sizeof(ShaftConstants);
    constants.Usage = D3D11_USAGE_DYNAMIC;
    constants.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    constants.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    return SUCCEEDED(g_device->CreatePixelShader(g_mp_ray_mask, sizeof(g_mp_ray_mask), nullptr, &g_mask)) &&
           SUCCEEDED(g_device->CreatePixelShader(g_mp_ray_blur, sizeof(g_mp_ray_blur), nullptr, &g_blur)) &&
           SUCCEEDED(g_device->CreatePixelShader(g_mp_ray_shafts, sizeof(g_mp_ray_shafts), nullptr, &g_shafts)) &&
           SUCCEEDED(g_device->CreateBuffer(&constants, nullptr, &g_constants));
}

bool Upload(ID3D11DeviceContext* context, const ShaftConstants& constants)
{
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    if (FAILED(context->Map(g_constants, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
    {
        return false;
    }
    std::memcpy(mapped.pData, &constants, sizeof(constants));
    context->Unmap(g_constants, 0);
    return true;
}

OnScreen Project(const FrameInputs& inputs, const float* fromCamera)
{
    float seen[3] = {};
    for (int axis = 0; axis < 3; ++axis)
    {
        for (int row = 0; row < 3; ++row)
        {
            seen[axis] += fromCamera[row] * inputs.view[row][axis];
        }
    }
    OnScreen place = {};
    place.forward = seen[2];
    if (place.forward > 0.0f)
    {
        place.ndc[0] = seen[0] / seen[2] * inputs.projection[0][0];
        place.ndc[1] = seen[1] / seen[2] * inputs.projection[1][1];
        place.uv[0] = 0.5f + 0.5f * place.ndc[0];
        place.uv[1] = 0.5f - 0.5f * place.ndc[1];
    }
    return place;
}

float ReachClearOfTheCamera(const float* character)
{
    if (!(-character[2] > -kCharacterBelow && -character[2] < kCharacterAbove))
    {
        return kCharacterReach;
    }
    return std::min(kCharacterReach, std::hypot(character[0], character[1]) - kCameraClearance);
}

void BoxTheCharacter(const FrameInputs& inputs, unsigned width, unsigned height, float reach,
                     ShaftConstants& constants)
{
    const float size[2] = {static_cast<float>(width), static_cast<float>(height)};
    float least[2] = {size[0], size[1]};
    float most[2] = {};
    for (int corner = 0; corner < kCorners; ++corner)
    {
        const float fromCamera[3] = {constants.character[0] + ((corner & 1) ? reach : -reach),
                                     constants.character[1] + ((corner & 2) ? reach : -reach),
                                     constants.character[2] + ((corner & 4) ? kCharacterAbove : -kCharacterBelow)};
        const OnScreen place = Project(inputs, fromCamera);
        for (int axis = 0; axis < 2; ++axis)
        {
            const bool known = place.forward >= kLeastCornerDepth;
            least[axis] = std::min(least[axis], known ? place.uv[axis] * size[axis] : 0.0f);
            most[axis] = std::max(most[axis], known ? place.uv[axis] * size[axis] : size[axis]);
        }
    }
    std::memcpy(&constants.characterBox[0], least, sizeof(least));
    std::memcpy(&constants.characterBox[2], most, sizeof(most));
}

void KeepTheCharacterApart(const FrameInputs& inputs, unsigned width, unsigned height, ShaftConstants& constants)
{
    float position[3];
    if (!ReadOwnCharacter(position))
    {
        return;
    }
    float squared = 0.0f;
    for (int axis = 0; axis < 3; ++axis)
    {
        constants.character[axis] = position[axis] - inputs.camera[axis];
        squared += constants.character[axis] * constants.character[axis];
    }
    const float reach = ReachClearOfTheCamera(constants.character);
    if (!(squared <= kFarthestCharacter * kFarthestCharacter) || !(reach >= kLeastReach))
    {
        return;
    }
    constants.character[3] = reach * reach;
    constants.characterHeights[0] = kGroundAtTheFeet;
    constants.characterHeights[1] = kCharacterAbove;
    constants.characterHeights[2] = kGroundRise;
    constants.characterHeights[3] = 1.0f / kGroundFade;
    BoxTheCharacter(inputs, width, height, reach, constants);
}

void Report(const FrameInputs& inputs, const OnScreen& sun, const ShaftConstants& constants)
{
    const ULONGLONG now = GetTickCount64();
    if (now < g_nextReport)
    {
        return;
    }
    g_nextReport = now + kReportSpacingMs;
    const OnScreen feet = Project(inputs, constants.character);
    VF_LOG_INFO("mop: shafts: strength %.2f from %.3f %.3f on the screen, colour %.2f %.2f %.2f; own character %s, "
                "%.1f yd ahead at %.3f %.3f, reach %.2f, box %.0f %.0f to %.0f %.0f",
                constants.colour[3], sun.uv[0], sun.uv[1], constants.colour[0], constants.colour[1],
                constants.colour[2], constants.character[3] > 0.0f ? "kept apart" : "not found", feet.forward,
                feet.uv[0], feet.uv[1], std::sqrt(constants.character[3]), constants.characterBox[0],
                constants.characterBox[1], constants.characterBox[2], constants.characterBox[3]);
}

void DrawInto(ID3D11DeviceContext* context, const Target& rays, const Target* open, ID3D11PixelShader* shader,
              ID3D11ShaderResourceView* first, ID3D11ShaderResourceView* second)
{
    ID3D11RenderTargetView* const targets[2] = {rays.target, open ? open->target : nullptr};
    ID3D11ShaderResourceView* const none[2] = {};
    ID3D11ShaderResourceView* const read[2] = {first, second};
    context->PSSetShaderResources(0, 2, none);
    context->OMSetRenderTargets(2, targets, nullptr);
    context->PSSetShader(shader, nullptr, 0);
    context->PSSetShaderResources(0, 2, read);
    context->Draw(3, 0);
}
}

bool AimShafts(const FrameInputs& inputs, const ShaftLight& light, unsigned width, unsigned height,
               ShaftConstants& constants)
{
    constants = {};
    const OnScreen sun = Project(inputs, inputs.lightDirection);
    if (!(sun.forward > kLeastForward) || !(light.strength > 0.0f))
    {
        return false;
    }
    const float fade =
        std::clamp(kFadeEnd - std::max(std::fabs(sun.ndc[0]), std::fabs(sun.ndc[1])), 0.0f, 1.0f);
    if (!(light.strength * fade > kLeastStrength))
    {
        return false;
    }
    std::memcpy(constants.sun, sun.uv, sizeof(sun.uv));
    std::memcpy(constants.colour, light.colour, sizeof(light.colour));
    constants.colour[3] = light.strength * fade;
    KeepTheCharacterApart(inputs, width, height, constants);
    Report(inputs, sun, constants);
    return true;
}

bool ShaftsReady(ID3D11Device* device, unsigned width, unsigned height)
{
    if (device != g_device)
    {
        ReleaseShafts();
        g_device = device;
    }
    if (g_failed)
    {
        return false;
    }
    const unsigned rayWidth = std::max(width / kRayScale, 1u);
    const unsigned rayHeight = std::max(height / kRayScale, 1u);
    if ((g_constants || CreateShaders()) &&
        ((g_width == rayWidth && g_height == rayHeight) || CreateTargets(rayWidth, rayHeight)))
    {
        return true;
    }
    ReleaseShafts();
    g_device = device;
    g_failed = true;
    VF_LOG_ERROR("mop: the sun shafts could not create their Direct3D resources");
    return false;
}

bool DrawShafts(ID3D11DeviceContext* context, const ShaftPasses& passes, ShaftConstants& constants)
{
    constants.target[0] = static_cast<float>(g_width);
    constants.target[1] = static_cast<float>(g_height);
    constants.target[2] = 1.0f / constants.target[0];
    constants.target[3] = 1.0f / constants.target[1];
    constants.sun[2] = kBlurStep;
    if (!Upload(context, constants))
    {
        return false;
    }
    D3D11_VIEWPORT viewport = {};
    viewport.Width = constants.target[0];
    viewport.Height = constants.target[1];
    viewport.MaxDepth = 1.0f;
    ID3D11SamplerState* const clamped = nullptr;
    context->RSSetViewports(1, &viewport);
    context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    context->PSSetSamplers(0, 1, &clamped);
    DrawInto(context, g_rays[1], &g_open[1], g_mask, passes.depth, passes.scene);
    DrawInto(context, g_rays[0], &g_open[0], g_blur, g_rays[1].view, g_open[1].view);
    constants.sun[2] = kBlurStep / kBlurTaps;
    if (!Upload(context, constants))
    {
        return false;
    }
    DrawInto(context, g_rays[1], &g_open[1], g_blur, g_rays[0].view, g_open[0].view);
    DrawInto(context, g_rays[0], nullptr, g_shafts, g_rays[1].view, g_open[1].view);
    return true;
}

ID3D11ShaderResourceView* ShaftPicture()
{
    return g_rays[0].view;
}

ID3D11Buffer* ShaftConstantBuffer()
{
    return g_constants;
}

void ReleaseShafts()
{
    ReleaseTargets();
    SafeRelease(g_constants);
    SafeRelease(g_shafts);
    SafeRelease(g_blur);
    SafeRelease(g_mask);
    g_device = nullptr;
    g_failed = false;
}
}
