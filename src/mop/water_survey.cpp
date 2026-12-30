#include "water_survey.h"

#include "vtable_hook.h"
#include "../log.h"

#include <algorithm>
#include <cstdio>
#include <string>

namespace mop
{
namespace
{
constexpr size_t kSetTopologySlot = 24;
constexpr unsigned kMostSurveys = 24;
constexpr unsigned kMostSurveysOfOne = 3;
constexpr unsigned kFramesBetweenSurveys = 3600;
constexpr unsigned kMostVariants = 64;
constexpr UINT kTextures = 10;
constexpr UINT kMostRows = 32;
constexpr UINT kRowBytes = 16;

using SetTopologyFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, D3D11_PRIMITIVE_TOPOLOGY);

struct Record
{
    unsigned times = 0;
    unsigned lastFrame = 0;
};

SetTopologyFn g_realSetTopology = nullptr;
Record g_records[kWaterShaderKinds][kMostVariants];
WaterShaderChoice g_awaited;
unsigned g_surveys = 0;
unsigned g_frame = 0;

template <typename T>
void SafeRelease(T*& object)
{
    if (object)
    {
        object->Release();
        object = nullptr;
    }
}

std::string ShapeOf(ID3D11Resource* resource)
{
    D3D11_RESOURCE_DIMENSION dimension = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    if (resource)
    {
        resource->GetType(&dimension);
    }
    if (dimension != D3D11_RESOURCE_DIMENSION_TEXTURE2D)
    {
        return "none";
    }
    D3D11_TEXTURE2D_DESC shape = {};
    static_cast<ID3D11Texture2D*>(resource)->GetDesc(&shape);
    char text[64];
    std::snprintf(text, sizeof(text), "%ux%u format %d, %u level(s), %u sample(s)", shape.Width, shape.Height,
                  static_cast<int>(shape.Format), shape.MipLevels, shape.SampleDesc.Count);
    return text;
}

template <typename View>
std::string ShapeBehind(View* view)
{
    ID3D11Resource* resource = nullptr;
    if (view)
    {
        view->GetResource(&resource);
    }
    const std::string shape = ShapeOf(resource);
    SafeRelease(resource);
    return shape;
}

void LogTargets(ID3D11DeviceContext* context)
{
    ID3D11RenderTargetView* target = nullptr;
    ID3D11DepthStencilView* depth = nullptr;
    context->OMGetRenderTargets(1, &target, &depth);
    VF_LOG_INFO("mop:   drawn on %s, depth %s", ShapeBehind(target).c_str(), ShapeBehind(depth).c_str());
    SafeRelease(target);
    SafeRelease(depth);

    ID3D11BlendState* blend = nullptr;
    FLOAT factor[4] = {};
    UINT mask = 0;
    context->OMGetBlendState(&blend, factor, &mask);
    D3D11_BLEND_DESC blending = {};
    if (blend)
    {
        blend->GetDesc(&blending);
    }
    SafeRelease(blend);
    ID3D11DepthStencilState* depthState = nullptr;
    UINT reference = 0;
    context->OMGetDepthStencilState(&depthState, &reference);
    D3D11_DEPTH_STENCIL_DESC testing = {};
    if (depthState)
    {
        depthState->GetDesc(&testing);
    }
    SafeRelease(depthState);
    const D3D11_RENDER_TARGET_BLEND_DESC& first = blending.RenderTarget[0];
    VF_LOG_INFO("mop:   blending %s, source %d, target %d, written channels %u; depth test %s, writes %s, compares "
                "with %d, stencil %s",
                first.BlendEnable ? "on" : "off", static_cast<int>(first.SrcBlend), static_cast<int>(first.DestBlend),
                static_cast<unsigned>(first.RenderTargetWriteMask), testing.DepthEnable ? "on" : "off",
                testing.DepthWriteMask == D3D11_DEPTH_WRITE_MASK_ALL ? "on" : "off",
                static_cast<int>(testing.DepthFunc), testing.StencilEnable ? "on" : "off");
}

void LogTextures(ID3D11DeviceContext* context)
{
    ID3D11ShaderResourceView* views[kTextures] = {};
    context->PSGetShaderResources(0, kTextures, views);
    for (UINT slot = 0; slot < kTextures; ++slot)
    {
        if (views[slot])
        {
            VF_LOG_INFO("mop:   texture %u is %s", slot, ShapeBehind(views[slot]).c_str());
            views[slot]->Release();
        }
    }
}

void LogRows(const float* values, UINT rows)
{
    std::string line;
    for (UINT row = 0; row < rows; ++row)
    {
        char text[96];
        const float* value = values + row * 4;
        std::snprintf(text, sizeof(text), " %u: %.4g %.4g %.4g %.4g;", row, value[0], value[1], value[2], value[3]);
        line += text;
        if (row % 8 == 7 || row + 1 == rows)
        {
            VF_LOG_INFO("mop:   constants%s", line.c_str());
            line.clear();
        }
    }
}

void LogConstants(ID3D11DeviceContext* context)
{
    ID3D11Buffer* buffer = nullptr;
    context->PSGetConstantBuffers(0, 1, &buffer);
    if (!buffer)
    {
        VF_LOG_INFO("mop:   no constants");
        return;
    }
    D3D11_BUFFER_DESC shape = {};
    buffer->GetDesc(&shape);
    const UINT bytes = shape.ByteWidth;
    shape.Usage = D3D11_USAGE_STAGING;
    shape.BindFlags = 0;
    shape.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    shape.MiscFlags = 0;
    ID3D11Device* device = nullptr;
    context->GetDevice(&device);
    ID3D11Buffer* copy = nullptr;
    if (SUCCEEDED(device->CreateBuffer(&shape, nullptr, &copy)))
    {
        context->CopyResource(copy, buffer);
        D3D11_MAPPED_SUBRESOURCE mapped = {};
        if (SUCCEEDED(context->Map(copy, 0, D3D11_MAP_READ, 0, &mapped)))
        {
            VF_LOG_INFO("mop:   %u bytes of constants", bytes);
            LogRows(static_cast<const float*>(mapped.pData), std::min(bytes / kRowBytes, kMostRows));
            context->Unmap(copy, 0);
        }
    }
    SafeRelease(copy);
    SafeRelease(device);
    SafeRelease(buffer);
}

void Survey(ID3D11DeviceContext* context)
{
    VF_LOG_INFO("mop: water %s, variant %u, in frame %u:", NameOf(g_awaited.kind), g_awaited.variant, g_frame);
    LogTargets(context);
    LogTextures(context);
    LogConstants(context);
}

void STDMETHODCALLTYPE SetTopologyWrapper(ID3D11DeviceContext* context, D3D11_PRIMITIVE_TOPOLOGY topology)
{
    const SetTopologyFn real = g_realSetTopology;
    if ((*reinterpret_cast<void***>(context))[kSetTopologySlot] == reinterpret_cast<void*>(&SetTopologyWrapper))
    {
        HookVtableSlot(context, kSetTopologySlot, reinterpret_cast<void*>(real));
    }
    if (g_awaited.kind != WaterShader::None)
    {
        Survey(context);
        g_awaited = {};
    }
    real(context, topology);
}
}

void SurveyNextWaterDraw(ID3D11DeviceContext* context, const WaterShaderChoice& choice)
{
    if (g_surveys >= kMostSurveys || choice.variant >= kMostVariants || g_awaited.kind != WaterShader::None)
    {
        return;
    }
    Record& record = g_records[static_cast<int>(choice.kind)][choice.variant];
    if (record.times >= kMostSurveysOfOne ||
        (record.times > 0 && g_frame - record.lastFrame < kFramesBetweenSurveys))
    {
        return;
    }
    void* original = reinterpret_cast<void*>(g_realSetTopology);
    if (!RenewVtableSlot(context, kSetTopologySlot, reinterpret_cast<void*>(&SetTopologyWrapper), original))
    {
        return;
    }
    g_realSetTopology = reinterpret_cast<SetTopologyFn>(original);
    ++record.times;
    record.lastFrame = g_frame;
    ++g_surveys;
    g_awaited = choice;
}

void FinishSurveyFrame()
{
    ++g_frame;
}
}
