cbuffer SunShafts : register(b3)
{
    float4 rayTarget;
    float4 raySun;
    float4 rayColour;
    float4 rayCharacter;
    float4 rayCharacterBox;
    float4 rayCharacterHeights;
};

static const float kSkyLeastDepth = 0.99903;

float2 RayTargetSize()
{
    return rayTarget.xy;
}

float2 RayTexelSize()
{
    return rayTarget.zw;
}

float2 SunUv()
{
    return raySun.xy;
}

float ShaftStrength()
{
    return rayColour.w;
}

bool KeepsTheCharacterApart()
{
    return rayCharacter.w > 0.0;
}
