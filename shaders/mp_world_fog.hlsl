Texture2D<float> DepthBuffer : register(t0);

cbuffer WorldFog : register(b0)
{
    float4 cameraRight;
    float4 cameraUp;
    float4 cameraForward;
    float4 cameraPosition;
    float4 projection;
    float4 lightDirection;
    float4 fogColour;
    float4 screen;
    float4 layers;
    float4 ground;
};

struct Vertex
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

static const float3 kLightTint = float3(1.0, 0.92, 0.78);
static const float kGlowSharpness = 6.0;
static const float kHighestStart = 4.0;

float LayerDepth(float density, float height, float above, float rise, float travelled)
{
    float start = density * exp(-max(above, -kHighestStart * height) / height);
    float climb = clamp(rise * travelled / height, -8.0, 60.0);
    float share = abs(climb) < 1.0e-3 ? 1.0 - climb * 0.5 : (1.0 - exp(-climb)) / climb;
    return start * travelled * share;
}

float Dither(float2 pixel)
{
    return frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715)))) - 0.5;
}

float4 main(Vertex vertex) : SV_Target
{
    float2 pixel = vertex.uv * screen.xy;
    float2 clip = float2(vertex.uv.x * 2.0 - 1.0, 1.0 - vertex.uv.y * 2.0);
    float3 ray = cameraRight.xyz * (clip.x / projection.x) + cameraUp.xyz * (clip.y / projection.y) +
                 cameraForward.xyz;
    float rayLength = length(ray);
    float3 direction = ray / rayLength;

    float depth = DepthBuffer.Load(int3(int2(pixel), 0));
    float worldDepth = saturate((depth - screen.z) / (screen.w - screen.z));
    float distance = min(projection.w / min(worldDepth - projection.z, -1.0e-7), ground.y);
    float travelled = distance * rayLength;

    float above = cameraPosition.z - ground.x;
    float opticalDepth = LayerDepth(layers.x, layers.y, above, direction.z, travelled) +
                         LayerDepth(layers.z, layers.w, above, direction.z, travelled);

    float towardsLight = dot(direction, lightDirection.xyz) * 0.5 + 0.5;
    float glow = pow(saturate(towardsLight), kGlowSharpness) * lightDirection.w;
    float3 colour = fogColour.rgb * (1.0 + glow * kLightTint);
    return float4(colour + Dither(pixel) / 255.0, 1.0 - exp(-opticalDepth));
}
