import FrameData;
import VertexInput;

[[vk::binding(0, 0)]] ConstantBuffer<FrameUniforms> gFrame;
[[vk::binding(1, 0)]] StructuredBuffer<ObjectData> gObjects;

[[vk::push_constant]] DrawPushConstants gDraw;

struct ErrorVsOut {
    float4 clipPos : SV_Position;
};

[shader("vertex")]
ErrorVsOut vsMain(GltfVertexInput input) {
    ErrorVsOut output;
    ObjectData obj = gObjects[gDraw.objectIndex];
    float4 worldPos = mul(obj.worldMatrix, float4(input.position, 1.0));
    output.clipPos = mul(gFrame.viewProj, worldPos);
    return output;
}

[shader("fragment")]
float4 fsMain(ErrorVsOut input) : SV_Target0 {
    return float4(1.0, 0.0, 1.0, 1.0);
}
