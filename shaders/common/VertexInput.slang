module VertexInput;

// glTF 2.0 aligned primary vertex stream (ADR-0005)
public struct GltfVertexInput {
    public float3 position : POSITION;
    public float3 normal   : NORMAL;
    public float4 tangent  : TANGENT;
    public float2 uv0      : TEXCOORD0;
};
