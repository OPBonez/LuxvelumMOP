#include "mp_zone_march.hlsli"
#include "mp_half_fog.hlsli"

HalfFog main(Vertex vertex)
{
    int2 texel = int2(uint2(vertex.position.xy) * kHalfScale);
    float2 uv = (texel + 0.5) / screen.xy;
    FogRay ray = RayTo(uv, DepthBuffer.Load(int3(texel, 0)));
    float lampLight;
    float4 fog = FogAlong(ray, uv, lampLight);
    HalfFog held;
    held.lightAndTransmittance = float4(fog.rgb, 1.0 - fog.a);
    held.reachAndLampLight = float2(ray.sky ? -ray.travelled : ray.travelled, lampLight);
    return held;
}
