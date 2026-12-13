// Streams the grass patch grid around the camera: every dispatch thread evaluates one world-aligned
// grid cell, samples the terrain on the GPU and writes the visible patch records into the per-frame
// list while accumulating the indirect mesh dispatch count.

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
[[vk::binding(0, 1)]] StructuredBuffer<float> gHeights;
[[vk::binding(1, 1)]] StructuredBuffer<uint> gBiomes;
[[vk::binding(2, 1)]] RWStructuredBuffer<GpuGrassPatch> gVisiblePatches;
// x: accumulated mesh task group count (rewritten by the CPU each frame), y/z: 1.
[[vk::binding(3, 1)]] RWStructuredBuffer<uint> gIndirect;

[numthreads(64, 1, 1)]
void computeMain(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    const uint cellIndex = dispatchThreadId.x;
    if (cellIndex >= gPush.patchParams.z)
    {
        return;
    }

    // World-aligned grid around the camera. The CPU sizes the dispatch with the same derivation, so
    // the grid can stream continuously without re-uploading any patch data.
    const float spacing = max(gPush.gridParams.z, 0.25);
    const int halfCount = int(ceil(gPush.timeParams.z / spacing));
    const int side = 2 * halfCount + 1;
    const int2 offset = int2(int(cellIndex) % side, int(cellIndex) / side);
    const float2 cameraCell = floor(gScene.cameraPosition.xz / spacing);
    const int2 cell = int2(cameraCell) + offset - halfCount;
    const float2 centerXz = (float2(cell) + 0.5) * spacing;

    float height = 0.0;
    if (!GrassSampleTerrain(gHeights, gPush, centerXz, height))
    {
        return;
    }
    if (height <= gPush.terrainParams.w)
    {
        return;
    }

    const float3 normal = GrassTerrainNormal(gHeights, gPush, centerXz);
    if (normal.y < gPush.gridParams.y)
    {
        return;
    }

    const uint biome = GrassBiomeAt(gBiomes, gPush, centerXz);
    if (biome != kGrassBiomeGrassland && biome != kGrassBiomeForest)
    {
        return;
    }

    const uint seed = GrassPatchSeed(gPush, cell);
    const float heightVariation = 0.8 + 0.4 * GrassRand(seed, 7u, 0u);
    const float patchRadius = gPush.gridParams.w;

    GpuGrassPatch patch;
    patch.positionHeight = float4(
        centerXz.x,
        height,
        centerXz.y,
        gPush.clumpParams.z * heightVariation);
    patch.normalRadius = float4(normal, patchRadius);
    patch.directionSeed = float4(
        6.28318530718 * GrassRand(seed, 3u, 0u),
        asfloat(seed),
        0.0,
        0.0);

    const float bladeHeight = patch.positionHeight.w;
    const float sphereRadius = patchRadius + bladeHeight * 1.5 + 1.0;
    const float3 sphereCenter = patch.positionHeight.xyz + normal * (bladeHeight * 0.5);
    if (length(sphereCenter - gScene.cameraPosition.xyz) - sphereRadius > gPush.timeParams.z)
    {
        return;
    }
    if (GrassOutsideFrustum(gScene.viewProjection, sphereCenter, sphereRadius))
    {
        return;
    }

    uint slot = 0;
    InterlockedAdd(gIndirect[0], 1u, slot);
    if (slot < gPush.patchParams.z)
    {
        gVisiblePatches[slot] = patch;
    }
}
