// Culls the generated grass patches into a per-frame visible list and accumulates the indirect mesh
// dispatch count. One thread per candidate patch.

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
[[vk::binding(0, 1)]] StructuredBuffer<GpuGrassPatch> gPatches;
[[vk::binding(1, 1)]] RWStructuredBuffer<uint> gVisiblePatches;
// x: accumulated mesh task group count (rewritten by the CPU each frame), y/z: 1.
[[vk::binding(2, 1)]] RWStructuredBuffer<uint> gIndirect;

[numthreads(64, 1, 1)]
void computeMain(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    const uint patchIndex = dispatchThreadId.x;
    if (patchIndex >= gPush.patchParams.z)
    {
        return;
    }

    const GpuGrassPatch patch = gPatches[patchIndex];
    // The patch sphere covers the scatter disk plus the blades growing from it.
    const float bladeHeight = patch.positionHeight.w;
    const float radius = patch.normalRadius.w + bladeHeight * 1.5 + 1.0;
    const float3 center = patch.positionHeight.xyz + patch.normalRadius.xyz * (bladeHeight * 0.5);

    const float distance = length(center - gScene.cameraPosition.xyz);
    if (distance - radius > gPush.timeParams.z)
    {
        return;
    }
    if (GrassOutsideFrustum(gScene.viewProjection, center, radius))
    {
        return;
    }

    uint slot = 0;
    InterlockedAdd(gIndirect[0], 1u, slot);
    if (slot < gPush.patchParams.z)
    {
        gVisiblePatches[slot] = patchIndex;
    }
}
