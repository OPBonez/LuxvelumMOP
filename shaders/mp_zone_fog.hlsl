#include "mp_zone_march.hlsli"
#include "mp_half_fog.hlsli"

Texture2D<float4> SceneBeforeFog : register(t1);
Texture2D<float4> ShaftPicture : register(t5);
Texture2D<float4> HalfLight : register(t8);
Texture2D<float2> HalfReach : register(t9);

static const float kHighlightKnee = 0.8;
static const float kCentreCoverage = 0.5;
static const float kNeighbourCoverage = 0.125;
static const float kMostRebuiltChange = 0.1;
static const float kLampEdgeYards = 5.0;

float3 RollOffHighlights(float3 colour, float3 knee)
{
    float3 span = max(1.0 - knee, 1.0e-4);
    return colour <= knee ? colour : knee + span * (1.0 - exp(-(colour - knee) / span));
}

float3 BeforeClientGlow(float3 onScreen, float glow)
{
    return 2.0 * onScreen / (1.0 + sqrt(1.0 + 4.0 * glow * onScreen));
}

float CoveredByTheCharacter(float2 pixel, float depth)
{
    float covered = ShareOfTheOwnCharacter(pixel, depth) * kCentreCoverage;
    [branch] if (KeepsTheCharacterApart() && all(pixel >= rayCharacterBox.xy) && all(pixel <= rayCharacterBox.zw))
    {
        static const float2 kNeighbours[4] = {{1.0, 0.0}, {-1.0, 0.0}, {0.0, 1.0}, {0.0, -1.0}};
        [unroll] for (int index = 0; index < 4; ++index)
        {
            float2 beside = clamp(pixel + kNeighbours[index], 0.5, screen.xy - 0.5);
            covered += ShareOfTheOwnCharacter(beside, DepthBuffer.Load(int3(int2(beside), 0))) * kNeighbourCoverage;
        }
    }
    return covered;
}

float3 AddShafts(float3 colour, float2 uv, float share, float glow)
{
    float3 shafts = ShaftPicture.SampleLevel(WrapSampler, uv, 0.0).rgb * rayColour.rgb * (ShaftStrength() * share);
    float3 onScreen = colour * (1.0 + glow * colour);
    onScreen += max(1.0 - onScreen, 0.0) * (1.0 - exp(-max(shafts, 0.0)));
    return BeforeClientGlow(onScreen, glow);
}

float Brightest(float3 colour)
{
    return max(colour.r, max(colour.g, colour.b));
}

bool RebuildFog(int2 texel, FogRay ray, float3 scene, out float4 fog)
{
    int2 last = int2(ceil(screen.xy / kHalfScale)) - 1;
    float behind = Brightest(scene);
    float4 sum = 0.0;
    float count = 0.0;
    [unroll] for (int index = 0; index < 4; ++index)
    {
        int2 neighbour = min(int2(uint2(texel) / kHalfScale) + (texel & 1) * int2(index & 1, index >> 1), last);
        float4 held = HalfLight.Load(int3(neighbour, 0));
        float2 reach = HalfReach.Load(int3(neighbour, 0));
        float stretch = ray.travelled / max(abs(reach.x), 1.0e-3);
        float transmittance = pow(max(held.a, 0.0), stretch);
        float growth = held.a < 1.0 - 1.0e-5 ? (1.0 - transmittance) / (1.0 - held.a) : stretch;
        float light = Brightest(held.rgb);
        float apart = abs(ray.travelled - abs(reach.x));
        float change = abs(growth - 1.0) * light + behind * abs(transmittance - held.a) +
                       reach.y * apart / (apart + kLampEdgeYards);
        bool fits = (reach.x < 0.0) == ray.sky && change <= kMostRebuiltChange * (light + behind * held.a + 1.0e-4);
        sum += fits ? float4(held.rgb * growth, 1.0 - transmittance) : 0.0;
        count += fits ? 1.0 : 0.0;
    }
    fog = sum / max(count, 1.0);
    return count > 0.0;
}

float4 main(Vertex vertex) : SV_Target
{
    float2 pixel = vertex.uv * screen.xy;
    int3 texel = int3(int2(pixel), 0);
    float depth = DepthBuffer.Load(texel);
    FogRay ray = RayTo(vertex.uv, depth);
    float3 scene = pow(abs(SceneBeforeFog.Load(texel).rgb), 2.2);
    float lampLight;
    float4 fog;
#if HALF
    [branch] if (!RebuildFog(texel.xy, ray, scene, fog))
#endif
    {
        fog = FogAlong(ray, vertex.uv, lampLight);
    }
    float3 lit = RollOffHighlights(scene * (1.0 - fog.a) + fog.rgb, max(kHighlightKnee, scene));
    float3 colour = pow(max(lit, 0.0), 1.0 / 2.2);
    colour = lerp(colour, BeforeClientGlow(colour, ClientGlow()), fog.a);
#if SHAFTS
    [branch] if (ShaftStrength() > 0.0)
    {
        colour = AddShafts(colour, vertex.uv, 1.0 - CoveredByTheCharacter(pixel, depth), ClientGlow());
    }
#endif
    return float4(colour + Dither(pixel) / 255.0, 1.0);
}
