#include "pipeline_state.h"

namespace mop
{
namespace
{
template <typename T>
void SafeRelease(T*& object)
{
    if (object)
    {
        object->Release();
        object = nullptr;
    }
}
}

void SavePipelineState(ID3D11DeviceContext* context, PipelineState& state)
{
    context->RSGetViewports(&state.viewportCount, state.viewports);
    context->RSGetScissorRects(&state.scissorCount, state.scissors);
    context->RSGetState(&state.rasteriser);
    context->OMGetBlendState(&state.blend, state.blendFactor, &state.sampleMask);
    context->OMGetDepthStencilState(&state.depthStencil, &state.stencilReference);
    context->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, state.renderTargets, &state.depthView);
    context->VSGetShader(&state.vertexShader, nullptr, nullptr);
    context->PSGetShader(&state.pixelShader, nullptr, nullptr);
    context->GSGetShader(&state.geometryShader, nullptr, nullptr);
    context->HSGetShader(&state.hullShader, nullptr, nullptr);
    context->DSGetShader(&state.domainShader, nullptr, nullptr);
    context->VSGetConstantBuffers(0, 1, state.vertexConstants);
    context->PSGetConstantBuffers(0, kSavedPixelConstantSlots, state.pixelConstants);
    context->PSGetShaderResources(0, kSavedShaderResourceSlots, state.pixelResources);
    context->PSGetSamplers(0, 1, state.pixelSamplers);
    context->IAGetInputLayout(&state.inputLayout);
    context->IAGetPrimitiveTopology(&state.topology);
    context->IAGetIndexBuffer(&state.indexBuffer, &state.indexFormat, &state.indexOffset);
    context->IAGetVertexBuffers(0, 1, state.vertexBuffers, state.vertexStrides, state.vertexOffsets);
}

void RestorePipelineState(ID3D11DeviceContext* context, PipelineState& state)
{
    context->RSSetViewports(state.viewportCount, state.viewports);
    context->RSSetScissorRects(state.scissorCount, state.scissors);
    context->RSSetState(state.rasteriser);
    context->OMSetBlendState(state.blend, state.blendFactor, state.sampleMask);
    context->OMSetDepthStencilState(state.depthStencil, state.stencilReference);
    context->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, state.renderTargets, state.depthView);
    context->VSSetShader(state.vertexShader, nullptr, 0);
    context->PSSetShader(state.pixelShader, nullptr, 0);
    context->GSSetShader(state.geometryShader, nullptr, 0);
    context->HSSetShader(state.hullShader, nullptr, 0);
    context->DSSetShader(state.domainShader, nullptr, 0);
    context->VSSetConstantBuffers(0, 1, state.vertexConstants);
    context->PSSetConstantBuffers(0, kSavedPixelConstantSlots, state.pixelConstants);
    context->PSSetShaderResources(0, kSavedShaderResourceSlots, state.pixelResources);
    context->PSSetSamplers(0, 1, state.pixelSamplers);
    context->IASetInputLayout(state.inputLayout);
    context->IASetPrimitiveTopology(state.topology);
    context->IASetIndexBuffer(state.indexBuffer, state.indexFormat, state.indexOffset);
    context->IASetVertexBuffers(0, 1, state.vertexBuffers, state.vertexStrides, state.vertexOffsets);

    SafeRelease(state.rasteriser);
    SafeRelease(state.blend);
    SafeRelease(state.depthStencil);
    for (auto& view : state.renderTargets)
    {
        SafeRelease(view);
    }
    SafeRelease(state.depthView);
    SafeRelease(state.vertexShader);
    SafeRelease(state.pixelShader);
    SafeRelease(state.geometryShader);
    SafeRelease(state.hullShader);
    SafeRelease(state.domainShader);
    SafeRelease(state.vertexConstants[0]);
    for (auto& buffer : state.pixelConstants)
    {
        SafeRelease(buffer);
    }
    for (auto& view : state.pixelResources)
    {
        SafeRelease(view);
    }
    SafeRelease(state.pixelSamplers[0]);
    SafeRelease(state.inputLayout);
    SafeRelease(state.indexBuffer);
    SafeRelease(state.vertexBuffers[0]);
}
}
