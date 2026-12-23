// Streams the grass patch grid around the camera: every dispatch thread evaluates one world-aligned
// grid cell, samples the terrain on the GPU and writes the visible patch records into the per-frame
// list while accumulating the indirect mesh dispatch count for the near and far meadow tiers.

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
// Two mesh task commands: [0..2] near tier group count (y/z = 1), [3..5] far tier group count.
[[vk::binding(3, 1)]] RWStructuredBuffer<uint> gIndirect;

[numthreads(64, 1, 1)]
void computeMain(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    const uint nearCells = gPush.patchParams.z;
    const uint farCells = uint(gPush.farParams.w + 0.5);
    const uint cellIndex = dispatchThreadId.x;
    if (cellIndex >= nearCells + farCells)
    {
        return;
    }
    const bool farTier = cellIndex >= nearCells;
    const uint localIndex = farTier ? cellIndex - nearCells : cellIndex;

    // World-aligned grid around the camera. The CPU sizes the dispatch with the same derivation, so
    // the grid can stream continuously without re-uploading any patch data. The near tier is dense
    // (2 m patches); the far tier is coarse (10 m patches of wide blades) and starts just past the
    // near cull distance.
    const float spacing = max(farTier ? gPush.farParams.x : gPush.gridParams.z, 0.25);
    const float endDistance = farTier ? gPush.farParams.z : gPush.timeParams.z;
    const int halfCount = int(ceil(endDistance / spacing));
    const int side = 2 * halfCount + 1;
    const int2 offset = int2(int(localIndex) % side, int(localIndex) / side);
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

    // Keep the far grid's patch seeds distinct from the near grid's at the same coordinates.
    const int2 seedCell = cell + (farTier ? int2(4099, 7919) : int2(0, 0));
    const uint seed = GrassPatchSeed(gPush, seedCell);
    const float heightVariation = 0.8 + 0.4 * GrassRand(seed, 7u, 0u);
    const float patchRadius = farTier ? gPush.farParams.y : gPush.gridParams.w;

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
    const float centerDistance = length(sphereCenter - gScene.cameraPosition.xyz);
    if (centerDistance - sphereRadius > endDistance)
    {
        return;
    }
    // The far tier takes over past the near cull distance; skip its cells inside the near ring so
    // the two tiers do not double up.
    if (farTier && centerDistance < gPush.timeParams.z)
    {
        return;
    }
    if (GrassOutsideFrustum(gScene.viewProjection, sphereCenter, sphereRadius))
    {
        return;
    }

    uint slot = 0;
    if (farTier)
    {
        InterlockedAdd(gIndirect[3], 1u, slot);
        if (slot < farCells)
        {
            gVisiblePatches[nearCells + slot] = patch;
        }
    }
    else
    {
        InterlockedAdd(gIndirect[0], 1u, slot);
        if (slot < nearCells)
        {
            gVisiblePatches[slot] = patch;
        }
    }
}
