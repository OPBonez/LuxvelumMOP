#pragma once

#include <d3d11.h>

namespace mop
{
constexpr UINT kSavedShaderResourceSlots = 10;
constexpr UINT kSavedPixelConstantSlots = 4;

struct PipelineState
{
    UINT viewportCount = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    D3D11_VIEWPORT viewports[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE] = {};
    UINT scissorCount = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    D3D11_RECT scissors[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE] = {};
    ID3D11RasterizerState* rasteriser = nullptr;
    ID3D11BlendState* blend = nullptr;
    FLOAT blendFactor[4] = {};
    UINT sampleMask = 0;
    ID3D11DepthStencilState* depthStencil = nullptr;
    UINT stencilReference = 0;
    ID3D11RenderTargetView* renderTargets[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
    ID3D11DepthStencilView* depthView = nullptr;
    ID3D11VertexShader* vertexShader = nullptr;
    ID3D11PixelShader* pixelShader = nullptr;
    ID3D11GeometryShader* geometryShader = nullptr;
    ID3D11HullShader* hullShader = nullptr;
    ID3D11DomainShader* domainShader = nullptr;
    ID3D11Buffer* vertexConstants[1] = {};
    ID3D11Buffer* pixelConstants[kSavedPixelConstantSlots] = {};
    ID3D11ShaderResourceView* pixelResources[kSavedShaderResourceSlots] = {};
    ID3D11SamplerState* pixelSamplers[1] = {};
    ID3D11InputLayout* inputLayout = nullptr;
    D3D11_PRIMITIVE_TOPOLOGY topology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    ID3D11Buffer* indexBuffer = nullptr;
    DXGI_FORMAT indexFormat = DXGI_FORMAT_UNKNOWN;
    UINT indexOffset = 0;
    ID3D11Buffer* vertexBuffers[1] = {};
    UINT vertexStrides[1] = {};
    UINT vertexOffsets[1] = {};
};

void SavePipelineState(ID3D11DeviceContext* context, PipelineState& state);
void RestorePipelineState(ID3D11DeviceContext* context, PipelineState& state);
}
