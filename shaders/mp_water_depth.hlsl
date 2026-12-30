#include "mp_fog_frame.hlsli"

float main(Vertex vertex) : SV_Depth
{
    return DepthBuffer.Load(int3(int2(vertex.position.xy), 0));
}
