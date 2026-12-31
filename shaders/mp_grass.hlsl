#include "mp_grass_wind.hlsli"

cbuffer ClientConstants : register(b0)
{
    float4 client[32];
};

static const float kPhaseTurn = 6.28302;
static const int kFirstLamp = 10;
static const int kLampRows = 3;
static const int kLamps = 3;

#if INSTANCED
struct GrassVertex
{
    float3 position : POSITION;
    float2 texturePlace : TEXCOORD0;
    float2 weight : TEXCOORD1;
    float3 normal : NORMAL;
    float4 colour : COLOR0;
    float4 light : COLOR1;
    float3 place : TEXCOORD2;
    float4 turn : TEXCOORD3;
    float4 sizeAndPhase : TEXCOORD4;
};
#else
struct GrassVertex
{
    float3 position : POSITION;
    float3 normal : NORMAL;
    float4 colour : COLOR0;
    float4 light : COLOR1;
    float2 texturePlace : TEXCOORD0;
    float2 weightAndPhase : TEXCOORD1;
};
#endif

struct GrassPixel
{
    float4 position : SV_POSITION;
    float3 texturePlace : TEXCOORD0;
#if !PREPASS
    float fog : FOG0;
#endif
    float3 fromCamera : TEXCOORD1;
    float3 normal : TEXCOORD2;
#if !PREPASS
    float4 colour : COLOR0;
    float4 light : COLOR1;
#endif
#if SHADOWED
    float3 shadowPlace : TEXCOORD3;
#endif
};

struct Plant
{
    float3 place;
    float3 normal;
    float weight;
    float share;
};

float3 Turned(float3 direction)
{
    return float3(dot(client[19].xyz, direction), dot(client[20].xyz, direction), dot(client[21].xyz, direction));
}

Plant PlantOf(GrassVertex vertex)
{
    Plant plant;
#if INSTANCED
    float3 up = vertex.turn.xyz * 2.0 - 1.0;
    float3 side = float3(0.0, up.z, -up.y) * rsqrt(up.z * up.z + up.y * up.y);
    float3 front = cross(side, up);
    float sine;
    float cosine;
    sincos(vertex.turn.w * kPhaseTurn, sine, cosine);
    float3 across = front * cosine + side * sine;
    float3 along = side * cosine - front * sine;
    precise float3 turned = float3(dot(vertex.position.xy, float2(across.x, along.x)),
                                   dot(vertex.position.xy, float2(across.y, along.y)),
                                   dot(vertex.position, float3(across.z, along.z, up.z)));
    precise float3 place = turned * (vertex.sizeAndPhase.x * 2.0) + vertex.place;
    plant.place = place;
    plant.normal = vertex.normal * 2.0 - 1.0;
    plant.weight = vertex.weight.x;
    plant.share = vertex.sizeAndPhase.y;
#else
    precise float3 place = vertex.position + client[23].xyz;
    plant.place = place;
    plant.normal = vertex.normal;
    plant.weight = vertex.weightAndPhase.x;
    plant.share = frac(vertex.weightAndPhase.y / kPhaseTurn);
#endif
    return plant;
}

float FadeOf(GrassVertex vertex, float3 view)
{
    float far = saturate(length(view) * client[5].x + client[5].y);
#if SEE_THROUGH
#if INSTANCED
    float beyond = length(vertex.place - client[28].xyz) >= client[5].z ? 1.0 : 0.0;
#else
    float beyond = saturate(length(view - client[28].xyz) * client[5].z + client[5].w);
#endif
    far += client[28].w * (beyond * far - far);
#endif
    return far;
}

float3 LampLight(float3 view, float3 normal)
{
    float3 sum = 0.0;
    [loop] for (int lamp = 0; lamp < kLamps; ++lamp)
    {
        int row = kFirstLamp + lamp * kLampRows;
        float3 toLamp = Turned(client[row].xyz) - view;
        float square = dot(toLamp, toLamp);
        float facing = saturate(dot(toLamp * rsqrt(square), normal));
        float3 falloff = client[row + 2].xyz;
        sum += facing * client[row + 1].xyz / (falloff.x + falloff.y * sqrt(square) + falloff.z * square);
    }
    return sum;
}

GrassPixel main(GrassVertex vertex)
{
    Plant plant = PlantOf(vertex);
    float3 camera = -(client[19].xyz * client[19].w + client[20].xyz * client[20].w + client[21].xyz * client[21].w);
    precise float4 place = float4(BlownGrass(plant.place, plant.weight, plant.share, camera), 1.0);
    precise float4 view = float4(dot(client[19], place), dot(client[20], place), dot(client[21], place),
                                 dot(client[22], place));
    precise float4 clip = float4(dot(client[0], view), dot(client[1], view), dot(client[2], view),
                                 dot(client[3], view));

    GrassPixel pixel;
    pixel.position = clip;
    pixel.texturePlace = float3(vertex.texturePlace, FadeOf(vertex, view.xyz));
    pixel.fromCamera = view.xyz;
    pixel.normal = Turned(plant.normal);
#if !PREPASS
    pixel.fog = min(pow(max((view.z - client[4].w) * client[4].x + client[4].y, 0.0), client[4].z), 1.0);
    pixel.colour = vertex.colour;
    pixel.light = vertex.light;
#if LAMPS
    pixel.light.xyz += LampLight(view.xyz, pixel.normal);
#endif
#endif
#if SHADOWED
    pixel.shadowPlace = float3(dot(view, client[25]), dot(view, client[26]), dot(view, client[27]));
#endif
    return pixel;
}
