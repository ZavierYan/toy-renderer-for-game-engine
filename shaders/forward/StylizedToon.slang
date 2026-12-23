import FrameData;
import VertexInput;

[[vk::binding(0, 0)]] ConstantBuffer<FrameUniforms> gFrame;
[[vk::binding(1, 0)]] StructuredBuffer<ObjectData> gObjects;

struct ToonParams {
    float4 baseColor;
    float4 rimColor;
    float4 shadowTint;
    float rimPower;
    float bandCount;
    float specularSize;
    float _pad0;
};

[[vk::binding(0, 2)]] ParameterBlock<ToonParams> gMaterial;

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
    float3 V = normalize(gFrame.cameraPosExposure.xyz - input.worldPos);
    float3 L = normalize(gFrame.lightDirIntensity.xyz);
    float3 H = normalize(V + L);

    // Quantized stepped toon diffuse bands using shared scene directional light
    float rawNdotL = clamp(dot(N, L), 0.0, 1.0);
    float bands = max(gMaterial.bandCount, 1.0);
    float stepped = floor(rawNdotL * bands + 0.5) / bands;
    stepped = clamp(stepped, 0.0, 1.0);

    float3 lightRadiance = gFrame.lightColorAmbient.rgb * max(gFrame.lightDirIntensity.w * 0.45, 0.25);
    float3 baseLit = gMaterial.baseColor.rgb * lerp(gMaterial.shadowTint.rgb, lightRadiance, stepped);

    // Crisp toon specular highlight
    float specThreshold = clamp(1.0 - max(gMaterial.specularSize, 0.01), 0.5, 0.995);
    float specBand = smoothstep(specThreshold - 0.015, specThreshold + 0.015, max(dot(N, H), 0.0));
    float3 specColor = gFrame.lightColorAmbient.rgb * specBand * 0.45 * step(0.05, rawNdotL);

    // Fresnel rim light
    float rimPow = max(gMaterial.rimPower, 0.25);
    float fresnel = pow(clamp(1.0 - max(dot(N, V), 0.0), 0.0, 1.0), rimPow);
    float rimMask = smoothstep(0.35, 0.65, fresnel) * (0.35 + 0.65 * rawNdotL);
    float3 rimLit = gMaterial.rimColor.rgb * gMaterial.rimColor.a * rimMask;

    // Subtle hemisphere ambient from shared FrameUniforms
    float hemi = 0.5 + 0.5 * N.y;
    float3 ambient = gMaterial.baseColor.rgb * gFrame.ambientColorPad.rgb *
                     gFrame.lightColorAmbient.w * lerp(0.5, 1.0, hemi);

    return float4(baseLit + specColor + rimLit + ambient, gMaterial.baseColor.a);
}
