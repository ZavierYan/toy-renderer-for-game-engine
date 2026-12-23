import FrameData;
import VertexInput;

[[vk::binding(0, 0)]] ConstantBuffer<FrameUniforms> gFrame;
[[vk::binding(1, 0)]] StructuredBuffer<ObjectData> gObjects;

struct DebugParams {
    uint mode;            // 0 = World Normal + UV checker overlay, 1 = Pure World Normal, 2 = Pure UV
    float uvCheckerScale;
    float normalStrength;
    float _pad0;
};

[[vk::binding(0, 2)]] ParameterBlock<DebugParams> gMaterial;

[[vk::push_constant]] DrawPushConstants gDraw;

struct VsOut {
    float4 clipPos     : SV_Position;
    float3 worldPos    : TEXCOORD0;
    float3 worldNormal : TEXCOORD1;
    float2 uv          : TEXCOORD2;
};

[shader("vertex")]
VsOut vsMain(GltfVertexInput input) {
    VsOut output;
    ObjectData obj = gObjects[gDraw.objectIndex];
    float4 worldPos = mul(obj.worldMatrix, float4(input.position, 1.0));
    output.clipPos = mul(gFrame.viewProj, worldPos);
    output.worldPos = worldPos.xyz;
    output.worldNormal = normalize(mul((float3x3)obj.normalMatrix, input.normal));
    output.uv = input.uv0;
    return output;
}

[shader("fragment")]
float4 fsMain(VsOut input) : SV_Target0 {
    float3 N = normalize(input.worldNormal);
    float3 normalVis = clamp(N * 0.5 + 0.5, 0.0, 1.0) * max(gMaterial.normalStrength, 0.0);
    float2 uvFrac = frac(input.uv);
    float3 uvVis = float3(uvFrac.x, uvFrac.y, 0.0);

    float scale = max(gMaterial.uvCheckerScale, 1.0);
    float2 cell = floor(input.uv * scale);
    float checker = fmod(abs(cell.x + cell.y), 2.0);

    float3 outColor = normalVis;
    if (gMaterial.mode == 0u) {
        // World-space normal with subtle UV checker grid so both normal and UV are immediately readable
        float gridShade = lerp(0.72, 1.05, checker);
        outColor = lerp(normalVis * gridShade, uvVis, 0.20);
    } else if (gMaterial.mode == 1u) {
        outColor = normalVis;
    } else {
        outColor = uvVis * lerp(0.75, 1.0, checker);
    }

    return float4(outColor, 1.0);
}
