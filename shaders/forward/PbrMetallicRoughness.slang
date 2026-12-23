import FrameData;
import VertexInput;

[[vk::binding(0, 0)]] ConstantBuffer<FrameUniforms> gFrame;
[[vk::binding(1, 0)]] StructuredBuffer<ObjectData> gObjects;

struct PbrMaterialParams {
    float4 baseColorFactor;
    float metallicFactor;
    float roughnessFactor;
    float normalScale;
    float _pad0;
    Texture2D baseColorTex;
    Texture2D normalTex;
    Texture2D metallicRoughnessTex;
    SamplerState materialSampler;
};

[[vk::binding(0, 2)]] ParameterBlock<PbrMaterialParams> gMaterial;

[[vk::push_constant]] DrawPushConstants gDraw;

struct VsOut {
    float4 clipPos      : SV_Position;
    float3 worldPos     : TEXCOORD0;
    float3 worldNormal  : TEXCOORD1;
    float4 worldTangent : TEXCOORD2;
    float2 uv           : TEXCOORD3;
};

static const float kPi = 3.14159265359;

float DistributionGGX(float NdotH, float roughness) {
    float a = roughness * roughness;
    float a2 = a * a;
    float denom = (NdotH * NdotH) * (a2 - 1.0) + 1.0;
    return a2 / max(kPi * denom * denom, 1e-6);
}

float GeometrySchlickGGX(float NdotX, float roughness) {
    float r = roughness + 1.0;
    float k = (r * r) * 0.125;
    return NdotX / max(NdotX * (1.0 - k) + k, 1e-6);
}

float GeometrySmith(float NdotV, float NdotL, float roughness) {
    return GeometrySchlickGGX(NdotV, roughness) * GeometrySchlickGGX(NdotL, roughness);
}

float3 FresnelSchlick(float cosTheta, float3 F0) {
    float factor = pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
    return F0 + (1.0 - F0) * factor;
}

[shader("vertex")]
VsOut vsMain(GltfVertexInput input) {
    VsOut output;
    ObjectData obj = gObjects[gDraw.objectIndex];
    float4 worldPos = mul(obj.worldMatrix, float4(input.position, 1.0));
    output.clipPos = mul(gFrame.viewProj, worldPos);
    output.worldPos = worldPos.xyz;
    output.worldNormal = normalize(mul((float3x3)obj.normalMatrix, input.normal));
    float3 worldT = mul((float3x3)obj.worldMatrix, input.tangent.xyz);
    float tLen = length(worldT);
    output.worldTangent = float4((tLen > 1e-5) ? (worldT / tLen) : float3(1.0, 0.0, 0.0), input.tangent.w);
    output.uv = input.uv0;
    return output;
}

[shader("fragment")]
float4 fsMain(VsOut input) : SV_Target0 {
    float4 baseSample = gMaterial.baseColorTex.Sample(gMaterial.materialSampler, input.uv);
    float3 albedo = baseSample.rgb * gMaterial.baseColorFactor.rgb;
    float alpha = baseSample.a * gMaterial.baseColorFactor.a;

    float4 mrSample = gMaterial.metallicRoughnessTex.Sample(gMaterial.materialSampler, input.uv);
    float roughness = clamp(mrSample.g * gMaterial.roughnessFactor, 0.04, 1.0);
    float metallic = clamp(mrSample.b * gMaterial.metallicFactor, 0.0, 1.0);

    float3 N = normalize(input.worldNormal);
    float3 T = input.worldTangent.xyz - N * dot(N, input.worldTangent.xyz);
    float tLen = length(T);
    if (tLen > 1e-5) {
        T /= tLen;
        float3 B = cross(N, T) * input.worldTangent.w;
        float3 mapN = gMaterial.normalTex.Sample(gMaterial.materialSampler, input.uv).xyz * 2.0 - 1.0;
        mapN.xy *= gMaterial.normalScale;
        N = normalize(T * mapN.x + B * mapN.y + N * mapN.z);
    }

    float3 V = normalize(gFrame.cameraPosExposure.xyz - input.worldPos);
    float3 L = normalize(gFrame.lightDirIntensity.xyz);
    float3 H = normalize(V + L);

    float NdotV = max(dot(N, V), 1e-4);
    float NdotL = max(dot(N, L), 0.0);
    float NdotH = max(dot(N, H), 0.0);
    float HdotV = max(dot(H, V), 0.0);

    float3 F0 = lerp(float3(0.04, 0.04, 0.04), albedo, metallic);
    float D = DistributionGGX(NdotH, roughness);
    float G = GeometrySmith(NdotV, NdotL, roughness);
    float3 F = FresnelSchlick(HdotV, F0);

    float3 specular = (D * G * F) / max(4.0 * NdotV * NdotL, 1e-5);
    float3 kD = (1.0 - F) * (1.0 - metallic);
    float3 diffuse = kD * albedo / kPi;

    float3 radiance = gFrame.lightColorAmbient.rgb * gFrame.lightDirIntensity.w;
    float3 directLit = (diffuse + specular) * radiance * NdotL;

    float hemi = 0.5 + 0.5 * N.y;
    float3 ambientTint = gFrame.ambientColorPad.rgb * gFrame.lightColorAmbient.w * lerp(0.45, 1.15, hemi);
    float3 ambientLit = (albedo * (1.0 - 0.5 * metallic) + F0 * 0.25) * ambientTint;

    return float4(directLit + ambientLit, alpha);
}
