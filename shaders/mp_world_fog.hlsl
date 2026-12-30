#include "mp_fog_frame.hlsli"

static const float3 kLightTint = float3(1.0, 0.92, 0.78);
static const float kGlowSharpness = 6.0;
static const float kLevelRay = 0.05;

float ColumnBelow(float level, float height)
{
    return level > 0.0 ? height * (1.0 - exp(-level / height)) : level;
}

float LayerDepth(float density, float height, float above, float rise, float travelled)
{
    float climb = rise * travelled;
    float share = abs(climb) < kLevelRay
                      ? exp(-max(above + climb * 0.5, 0.0) / height)
                      : (ColumnBelow(above + climb, height) - ColumnBelow(above, height)) / climb;
    return density * travelled * share;
}

float4 main(Vertex vertex) : SV_Target
{
    float2 pixel = vertex.uv * screen.xy;
    float3 ray = RayAtUnitDepth(vertex.uv);
    float rayLength = length(ray);
    float3 direction = ray / rayLength;
    float travelled = ForwardDistance(DepthBuffer.Load(int3(int2(pixel), 0))) * rayLength;

    float above = cameraPosition.z - ground.x;
    float opticalDepth = LayerDepth(layers.x, layers.y, above, direction.z, travelled) +
                         LayerDepth(layers.z, layers.w, above, direction.z, travelled);

    float towardsLight = dot(direction, lightDirection.xyz) * 0.5 + 0.5;
    float glow = pow(saturate(towardsLight), kGlowSharpness) * lightDirection.w;
    float3 colour = fogColour.rgb * (1.0 + glow * kLightTint);
    return float4(colour + Dither(pixel) / 255.0, 1.0 - exp(-opticalDepth));
}
