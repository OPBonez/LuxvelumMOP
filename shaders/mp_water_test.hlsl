#include "mp_water_client.hlsli"

static const float kShallow = 2.0;
static const float kWading = 8.0;
static const float kDeep = 25.0;

float4 main(WaterVertex vertex) : SV_Target
{
#if KIND == 2
    return float4(0.8, 0.0, 0.8, 1.0);
#else
    float yards = WaterYards(vertex);
    float3 colour = yards < kShallow ? float3(0.9, 0.8, 0.1)
                  : yards < kWading  ? float3(0.1, 0.8, 0.2)
                  : yards < kDeep    ? float3(0.1, 0.7, 0.9)
                                     : float3(0.1, 0.2, 0.7);
    colour *= 0.75 + 0.25 * saturate(cos(yards * 6.2831853));
#if KIND == 1
    colour = lerp(colour, float3(0.9, 0.1, 0.1), 0.5);
#endif
    return float4(colour, 1.0);
#endif
}
