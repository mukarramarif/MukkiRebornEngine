// Procedural grass mesh shader. Each workgroup grows one streamed patch of Bezier blades grouped
// into tufts; the blade count drops with the camera distance and the remaining blades widen to keep
// the meadow reading as dense.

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
[[vk::binding(2, 1)]] StructuredBuffer<GpuGrassPatch> gVisiblePatches;

[shader("mesh")]
[outputtopology("triangle")]
[numthreads(128, 1, 1)]
void meshMain(
    uint gtid : SV_GroupThreadID,
    uint gid : SV_GroupID,
    out vertices GrassVertex verts[256],
    out indices uint3 tris[192])
{
    // Near and far meadow tiers share this shader; the draw's push constants select the patch list
    // slice, base capacity and LOD range.
    const uint patchBase = uint(gPush.tierParams.x + 0.5);
    const uint capacity = uint(gPush.tierParams.w + 0.5);
    const bool farTier = patchBase > 0u;
    if (gid.x >= capacity)
    {
        SetMeshOutputCounts(0, 0);
        return;
    }

    const GpuGrassPatch patch = gVisiblePatches[patchBase + gid.x];
    const float3 patchPosition = patch.positionHeight.xyz;
    const float3 up = normalize(patch.normalRadius.xyz);
    const float patchRadius = patch.normalRadius.w;

    // Blade level of detail: thin the patch out with distance and widen the remaining blades.
    // The far tier uses its own larger cull distance and a lower blade cap.
    const float endDistance = max(farTier ? gPush.farParams.z : gPush.timeParams.z, 1.0);
    const float distance = length(patchPosition - gScene.cameraPosition.xyz);
    const float lodStart = saturate(gPush.windParams.w) * endDistance;
    const float lodT = saturate((distance - lodStart) / max(endDistance - lodStart, 0.001));
    const float tierMaxBlades =
        gPush.tierParams.y > 0.5 ? gPush.tierParams.y : float(gPush.patchParams.x);
    const float bladeCountF = lerp(tierMaxBlades, 2.0, pow(lodT, 0.75));
    const uint bladeCount = uint(ceil(bladeCountF));

    const uint vertexCount = bladeCount * kGrassVerticesPerBlade;
    const uint triangleCount = bladeCount * kGrassTrianglesPerBlade;
    SetMeshOutputCounts(vertexCount, triangleCount);

    // Stable tangent frame around the patch normal (the cross with world up degenerates on flat
    // ground, so switch the helper axis when the normal points straight up).
    const float3 helper = abs(up.y) < 0.999 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
    const float3 tangent = normalize(cross(helper, up));
    const float3 bitangent = cross(up, tangent);
    const uint seed = asuint(patch.directionSeed.y);

    // Blades are grouped into a few tufts per patch so the meadow reads as clumps of grass instead
    // of a uniform carpet. The last tuft is smaller so the patch edge stays irregular.
    const uint clumpCount = max(gPush.patchParams.w, 1u);
    const float clumpRadius = patchRadius * gPush.clumpParams.x;

    for (uint i = 0; i < 2; ++i)
    {
        const uint vertId = gtid + kGrassGroupSize * i;
        if (vertId >= vertexCount)
        {
            break;
        }

        const uint bladeId = vertId / kGrassVerticesPerBlade;
        const uint localVertex = vertId % kGrassVerticesPerBlade;
        const float t = float(localVertex / 2u) / 3.0;
        const int sideSign = GrassSign(localVertex, 0u);

        // Tuft centre inside the patch disk.
        const uint clumpIndex = bladeId % clumpCount;
        const float clumpAngle = 6.28318530718 * GrassRand(seed, clumpIndex, 11u);
        const float clumpDistance =
            patchRadius * 0.6 * sqrt(GrassRand(seed, clumpIndex, 12u));
        const float3 clumpCenter =
            patchPosition +
            clumpDistance * (cos(clumpAngle) * tangent + sin(clumpAngle) * bitangent);
        const float clumpScale =
            clumpIndex + 1u == clumpCount ? 0.7 : 1.0;

        // Per-blade scatter inside the tuft and orientation.
        const float beta = 6.28318530718 * GrassRand(seed, bladeId, 1u);
        const float2 direction2 = float2(cos(beta), sin(beta));
        const float3 bladeDirection =
            normalize(direction2.x * tangent + direction2.y * bitangent);

        const float alpha = 6.28318530718 * GrassRand(seed, bladeId, 2u);
        const float offsetRadius =
            clumpRadius * clumpScale * sqrt(GrassRand(seed, bladeId, 3u));
        float3 bladePosition =
            clumpCenter + offsetRadius * (cos(alpha) * tangent + sin(alpha) * bitangent);

        // Ground each blade on the actual heightfield instead of the patch plane.
        float baseHeight = 0.0;
        if (GrassSampleTerrain(gHeights, gPush, bladePosition.xz, baseHeight))
        {
            bladePosition.y = baseHeight;
        }
        const float height = patch.positionHeight.w * (0.85 + 0.3 * GrassRand(seed, bladeId, 4u));

        const float widthScale = gPush.tierParams.z > 0.0 ? gPush.tierParams.z : 1.0;
        float width =
            gPush.timeParams.w * float(gPush.patchParams.x) / bladeCountF * widthScale;
        if (bladeId == bladeCount - 1u)
        {
            width *= frac(bladeCountF);
        }

        // Current and previous wind poses (the previous one drives motion vectors).
        const float3 wind = GrassWindOffset(bladePosition.xz, gPush.timeParams.x, gPush);
        const float3 previousWind = GrassWindOffset(bladePosition.xz, gPush.timeParams.y, gPush);

        float3 c0 = bladePosition;
        float3 c1 = c0 + up * height;
        float3 c2 = c1 + bladeDirection * (height * 0.3) + wind;
        MakePersistentLength(c0, c1, c2, height);

        float3 p1 = c0 + up * height;
        float3 p2 = p1 + bladeDirection * (height * 0.3) + previousWind;
        MakePersistentLength(c0, p1, p2, height);

        const float3 side = normalize(cross(bladeDirection, up));
        const float3 offsetDirection = float(sideSign) * width * side;
        c0 += offsetDirection;
        c1 += offsetDirection * 0.7;
        c2 += offsetDirection * 0.3;
        p1 += offsetDirection * 0.7;
        p2 += offsetDirection * 0.3;

        const float3 worldPosition = GrassBezier(c0, c1, c2, t);
        const float3 previousPosition = GrassBezier(c0, p1, p2, t);
        const float3 derivative = normalize(GrassBezierDerivative(c0, c1, c2, t));

        GrassVertex vertex;
        vertex.position = mul(gScene.viewProjection, float4(worldPosition, 1.0));
        vertex.worldPosition = worldPosition;
        vertex.normal = cross(side, derivative);
        vertex.previousClip = mul(gScene.previousViewProjection, float4(previousPosition, 1.0));
        vertex.rootHeight = c0.y;
        vertex.bladeHeight = height;
        vertex.groundNormal = up;
        verts[vertId] = vertex;
    }

    for (uint i = 0; i < 2; ++i)
    {
        const uint triId = gtid + kGrassGroupSize * i;
        if (triId >= triangleCount)
        {
            break;
        }

        const uint bladeId = triId / kGrassTrianglesPerBlade;
        const uint localTriangle = triId % kGrassTrianglesPerBlade;
        const uint base = bladeId * kGrassVerticesPerBlade + 2u * (localTriangle / 2u);
        tris[triId] = (localTriangle & 1u) == 0u
                          ? uint3(base, base + 1u, base + 2u)
                          : uint3(base + 3u, base + 2u, base + 1u);
    }
}
