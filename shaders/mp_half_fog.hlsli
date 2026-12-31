static const uint kHalfScale = 2;

struct HalfFog
{
    float4 lightAndTransmittance : SV_Target0;
    float2 reachAndLampLight : SV_Target1;
};
