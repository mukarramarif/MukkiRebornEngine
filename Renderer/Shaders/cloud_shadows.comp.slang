// Sun-projected cloud shadow map. Every texel represents a world XZ position where the sun ray
// enters the cloud layer (at the layer bottom); the shader marches that ray toward the sun through
// the layer and writes the remaining transmittance. The lighting pass projects each shaded world
// position onto the same entry plane and multiplies the sun's direct radiance by the sampled
// transmittance, so clouds darken the terrain, geometry and water.
//
// Density comes from cloud_density.slang so the shadow pattern matches the visible clouds.

#include "cloud_density.slang"

// Mirrors mukki::CloudShadowUniform in Renderer/Clouds/CloudSettings.h.
struct CloudShadowUniform
{
    float4 mapParams;    // x/y: world entry point at the map centre, z: extent (m), w: texel size
    float4 layerParams;  // x: bottom (m), y: top (m), z: density, w: unused (base shape only)
    float4 cloudParams;  // x: coverage, y: cloud type, z: curl strength, w: unused
    float4 windParams;   // xyz: wind offset (m)
    float4 sunParams;    // xyz: direction toward the sun, w: strength
    float4 noiseScales;  // x/y/z: base/detail/curl (1 / metres)
    float4 shadowParams; // x: resolution, y: enabled, z/w: unused
};

[[vk::binding(0, 0)]] ConstantBuffer<CloudShadowUniform> gShadow;
[[vk::binding(1, 0)]] Texture3D<float4> gBaseNoise;
[[vk::binding(2, 0)]] Texture2D<float4> gCurlNoise;
[[vk::binding(3, 0)]] RWTexture2D<float> gShadowOut;
[[vk::binding(4, 0)]] SamplerState gNoiseSampler;

// The layer is a few kilometres thick; 48 steps keep the ~40 m steps below the cloud feature size.
static const uint kShadowSteps = 48;

[numthreads(8, 8, 1)]
[shader("compute")]
void computeMain(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    const uint resolution = uint(max(gShadow.shadowParams.x, 1.0));
    const int2 texel = int2(dispatchThreadId.xy);
    if (texel.x >= int(resolution) || texel.y >= int(resolution))
    {
        return;
    }

    const float3 sunDirection = gShadow.sunParams.xyz;
    const float bottom = gShadow.layerParams.x;
    const float top = gShadow.layerParams.y;
    if (gShadow.shadowParams.y < 0.5 || sunDirection.y <= 1e-3 || top <= bottom)
    {
        gShadowOut[texel] = 1.0;
        return;
    }

    const float2 uv = (float2(texel) + 0.5) / float(resolution);
    const float2 entry = gShadow.mapParams.xy + (uv - 0.5) * gShadow.mapParams.z;
    const float3 start = float3(entry.x, bottom, entry.y);
    const float segment = (top - bottom) / sunDirection.y;
    const float stepSize = segment / float(kShadowSteps);
    const float3 windOffset = gShadow.windParams.xyz;

    float opticalDepth = 0.0;
    [loop]
    for (uint step = 0; step < kShadowSteps; ++step)
    {
        const float3 position = start + sunDirection * ((float(step) + 0.5) * stepSize);
        const float height01 = saturate((position.y - bottom) / (top - bottom));
        float extinction = 0.0;
        CloudBaseDensity(
            position,
            height01,
            windOffset,
            gShadow.noiseScales.xyz,
            gShadow.cloudParams.x,
            gShadow.cloudParams.y,
            gShadow.cloudParams.z,
            gShadow.layerParams.z,
            gBaseNoise,
            gCurlNoise,
            gNoiseSampler,
            extinction);
        opticalDepth += extinction * stepSize;
        if (opticalDepth > 8.0)
        {
            break;
        }
    }

    // Fake multiple scattering (same two-term Beer fit as the cloud lighting): thick clouds still let
    // a little diffuse sun light through instead of casting pitch black shadows.
    const float transmittance = exp(-opticalDepth) * 0.6 + exp(-opticalDepth * 0.25) * 0.4;
    gShadowOut[texel] = lerp(1.0, transmittance, gShadow.sunParams.w);
}
