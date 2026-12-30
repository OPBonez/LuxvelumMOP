static const int kShadowScale = 4;
static const float kFirstSlice = 6.25;
static const float kLastSlice = 7.0;

struct SlicedShadow
{
    float4 nearer : SV_Target0;
    float4 farther : SV_Target1;
};
