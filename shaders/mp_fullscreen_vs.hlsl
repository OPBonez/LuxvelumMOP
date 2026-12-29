struct Vertex
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

Vertex main(uint vertexId : SV_VertexID)
{
    Vertex vertex;
    vertex.uv = float2((vertexId << 1) & 2, vertexId & 2);
    vertex.position = float4(vertex.uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return vertex;
}
