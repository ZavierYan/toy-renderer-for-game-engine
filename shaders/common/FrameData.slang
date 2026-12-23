module FrameData;

public struct FrameUniforms {
    public float4x4 viewProj;
    public float4x4 invViewProj;
    public float4 cameraPosExposure;   // xyz = camera world pos, w = exposure
    public float4 lightDirIntensity;   // xyz = normalized direction toward light, w = intensity
    public float4 lightColorAmbient;   // xyz = directional light color, w = ambient intensity
    public float4 ambientColorPad;     // xyz = ambient tint, w = reserved
};

public struct ObjectData {
    public float4x4 worldMatrix;
    public float4x4 normalMatrix;
};

public struct DrawPushConstants {
    public uint objectIndex;
    public uint _pad0;
    public uint _pad1;
    public uint _pad2;
};
