// G-buffer fragment stage for the procedural grass mesh shader. Writes the same eight targets as
// gbuffer.frag.slang so the deferred lighting treats the blades as regular opaque geometry.

#include "grass.slang"

struct SceneUniform
{
    float4x4 viewProjection;
    float4x4 previousViewProjection;
    float4x4 view;
    float4x4 inverseViewProjection;
    float4 cameraPosition;
    float4 ambientColor;
    float4 clusterParams;
    uint4 clusterGrid;
    float4 screenSize;
    float4 reflectionParams;
    float4 sunDirection;
    float4 sunColor;
    float4 skySh[9];
    float4 skyParams;
    float4 skyZenith;
    float4 skyHorizon;
    float4 skyGround;
    float4 skyMap;
};

[[vk::binding(0, 0)]] ConstantBuffer<SceneUniform> gScene;
[[vk::push_constant]] ConstantBuffer<GrassPushConstants> gPush;

struct GBufferOutput
{
    [[vk::location(0)]] float4 albedo : SV_Target0;
    [[vk::location(1)]] float4 normal : SV_Target1;
    [[vk::location(2)]] float4 position : SV_Target2; // w: object index + 1 (0 = sky)
    [[vk::location(3)]] float4 motion : SV_Target3;   // xy: motion, zw: object UV
    [[vk::location(4)]] float4 specularF0 : SV_Target4;
    [[vk::location(5)]] float4 transmission : SV_Target5;
    [[vk::location(6)]] float4 attenuation : SV_Target6;
    [[vk::location(7)]] float4 sheen : SV_Target7;
};

[shader("fragment")]
GBufferOutput fragmentMain(GrassVertex input, bool isFrontFace : SV_IsFrontFace)
{
    // Faked self shadow: darken the blade near its root. The meadow also gets low-frequency color
    // patches so the field does not read as one flat green.
    const float heightFraction =
        saturate((input.worldPosition.y - input.rootHeight) / max(input.bladeHeight, 1.0e-4));
    const float selfShadow = pow(heightFraction, 1.5);
    const float meadowNoise = GrassNoise(input.worldPosition.xz * 0.25);
    const float3 grassColor = gPush.colorParams.rgb * selfShadow * (0.75 + 0.25 * meadowNoise);

    // Soften the blade normal toward the ground normal, as recommended by the sample.
    float3 normal = normalize(input.normal);
    if (!isFrontFace)
    {
        normal = -normal;
    }
    normal = normalize(lerp(normalize(input.groundNormal), normal, 0.35));

    // Motion vectors: the mesh shader evaluated the wind pose of the previous frame for the same
    // blade, so the reprojection follows the sway.
    float2 motion = float2(0.0, 0.0);
    if (input.previousClip.w > 1.0e-4)
    {
        const float2 previousNdc = input.previousClip.xy / input.previousClip.w;
        const float2 previousPixel = float2(
            (previousNdc.x * 0.5 + 0.5) * gScene.screenSize.x,
            (previousNdc.y * 0.5 + 0.5) * gScene.screenSize.y);
        motion = input.position.xy - previousPixel;
    }

    GBufferOutput output;
    output.albedo = float4(grassColor, gPush.colorParams.a);
    output.normal = float4(normal * 0.5 + 0.5, 0.0);
    output.position = float4(input.worldPosition, float(gPush.patchParams.y + 1u));
    output.motion = float4(motion, 0.0, 0.0);
    output.specularF0 = float4(0.04, 0.04, 0.04, 1.0);
    output.transmission = float4(0.0, 1.5, 0.0, 0.0);
    output.attenuation = float4(1.0, 1.0, 1.0, 0.0);
    output.sheen = float4(0.0, 0.0, 0.0, 0.0);
    return output;
}
