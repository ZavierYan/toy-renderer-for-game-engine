[[vk::binding(0, 1)]] Texture2D gSceneColorHDR;
[[vk::binding(1, 1)]] SamplerState gLinearSampler;

struct ToneMapPushConstants {
    float exposure;
    uint applySrgbEncode;
    uint _pad0;
    uint _pad1;
};

[[vk::push_constant]] ToneMapPushConstants gToneMap;

struct VsOut {
    float4 clipPos : SV_Position;
    float2 uv      : TEXCOORD0;
};

float3 AcesFilm(float3 x) {
    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

float3 LinearToSrgb(float3 linearColor) {
    float3 lo = linearColor * 12.92;
    float3 hi = 1.055 * pow(max(linearColor, float3(0.0, 0.0, 0.0)), float3(1.0 / 2.4)) - 0.055;
    return select(linearColor <= float3(0.0031308), lo, hi);
}

[shader("vertex")]
VsOut vsMain(uint vertexId : SV_VertexID) {
    VsOut output;
    float2 uv = float2((vertexId << 1) & 2, vertexId & 2);
    output.uv = uv;
    output.clipPos = float4(uv * 2.0 - 1.0, 0.0, 1.0);
    return output;
}

[shader("fragment")]
float4 fsMain(VsOut input) : SV_Target0 {
    float3 hdr = gSceneColorHDR.Sample(gLinearSampler, input.uv).rgb;
    float3 exposed = max(hdr * gToneMap.exposure, float3(0.0, 0.0, 0.0));
    float3 mapped = AcesFilm(exposed);
    if (gToneMap.applySrgbEncode != 0u) {
        mapped = LinearToSrgb(mapped);
    }
    return float4(mapped, 1.0);
}
