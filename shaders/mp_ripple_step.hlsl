static const uint kMostFootprints = 48;
static const float kEdgeRamp = 16.0;
static const float kFootprintCore = 0.20;
static const float kFootprintRim = 0.79;

cbuffer RippleStep : register(b11)
{
    float damping;
    uint footprintCount;
    float2 unused;
    float4 paths[kMostFootprints];
    float4 shapes[kMostFootprints];
};

Texture2D<float2> Ripples : register(t0);
SamplerState RippleSampler : register(s0);

struct SpreadVertex
{
    float4 clip : SV_Position;
    float2 here : TEXCOORD0;
    float4 before : TEXCOORD1;
    float4 after : TEXCOORD2;
};

float2 Spread(SpreadVertex vertex)
{
    float2 inward = min(vertex.here, 1.0 - vertex.here) * kEdgeRamp;
    float edge = saturate(min(inward.x, inward.y));
    float2 centre = Ripples.Sample(RippleSampler, vertex.here);
    float around = Ripples.Sample(RippleSampler, vertex.before.xy).x +
                   Ripples.Sample(RippleSampler, vertex.before.zw).x +
                   Ripples.Sample(RippleSampler, vertex.after.xy).x + Ripples.Sample(RippleSampler, vertex.after.zw).x;
    return float2(damping * edge * (0.5 * around - centre.y), centre.x);
}

float DistanceToPath(float2 place, float4 path)
{
    float2 along = path.zw - path.xy;
    float2 from = place - path.xy;
    float share = saturate(dot(from, along) / max(dot(along, along), 1.0e-6));
    return length(from - along * share);
}

float2 Pressed(float2 state, float2 place, float4 path, float4 shape)
{
    float weight = 1.0 - smoothstep(kFootprintCore, kFootprintRim, DistanceToPath(place, path) * shape.x);
    float held = weight * shape.z;
    float height = lerp(state.x, shape.y, held) + shape.y * (weight - held);
    return float2(height, lerp(state.y, height, held));
}

float4 main(SpreadVertex vertex) : SV_Target
{
    float2 state = Spread(vertex);
    [loop] for (uint index = 0; index < footprintCount; ++index)
    {
        state = Pressed(state, vertex.clip.xy, paths[index], shapes[index]);
    }
    return float4(state, 0.0, 1.0);
}
