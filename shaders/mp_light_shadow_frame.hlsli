static const int kShadowScale = 6;
static const float kFirstSlice = 6.25;
static const float kLastSlice = 7.0;
static const float4 kNearerPlaces = {0.0, 1.0, 2.0, 3.0};
static const float4 kFartherPlaces = {4.0, 5.0, 6.0, 7.0};

struct SlicedShadow
{
    float4 nearer : SV_Target0;
    float4 farther : SV_Target1;
};
