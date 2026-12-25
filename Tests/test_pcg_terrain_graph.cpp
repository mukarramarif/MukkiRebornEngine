#include "PCG/PcgTerrainGraph.h"

#include "Terrain/TerrainErosion.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <vector>

#include <gtest/gtest.h>

#include <glm/vec3.hpp>

namespace mukki
{
namespace
{

// Builds a heightfield from a per-vertex height/biome function.
TerrainHeightfield MakeHeightfield(
    std::uint32_t resolution,
    float sizeMeters,
    float waterLevelMeters,
    const std::function<float(std::uint32_t, std::uint32_t)>& heightAt,
    const std::function<TerrainBiome(std::uint32_t, std::uint32_t)>& biomeAt)
{
    TerrainHeightfield heightfield{};
    heightfield.settings.sizeMeters = sizeMeters;
    heightfield.settings.maxHeightMeters = 100.0f;
    heightfield.resolution = resolution;
    heightfield.cellSizeMeters = sizeMeters / static_cast<float>(resolution);
    heightfield.waterLevelMeters = waterLevelMeters;

    const std::size_t vertexCount =
        static_cast<std::size_t>(resolution + 1u) * (resolution + 1u);
    heightfield.heights.reserve(vertexCount);
    heightfield.biomes.reserve(vertexCount);
    heightfield.moisture.assign(vertexCount, 0.5f);
    for (std::uint32_t z = 0; z <= resolution; ++z)
    {
        for (std::uint32_t x = 0; x <= resolution; ++x)
        {
            heightfield.heights.push_back(heightAt(x, z));
            heightfield.biomes.push_back(biomeAt(x, z));
        }
    }
    ComputeTerrainNormals(
        heightfield.heights,
        resolution,
        heightfield.cellSizeMeters,
        heightfield.normals);
    return heightfield;
}

// Collects the boundary segments touching a region, sorted along their Z axis.
std::vector<std::pair<float, float>> SegmentsForRegion(
    const PcgTerrainGraph& graph,
    std::uint32_t regionId)
{
    std::vector<std::pair<float, float>> segments{};
    for (const PcgBoundary& boundary : graph.boundaries)
    {
        if (boundary.regionA != regionId)
        {
            continue;
        }
        segments.push_back({std::min(boundary.from.y, boundary.to.y),
                            std::max(boundary.from.y, boundary.to.y)});
    }
    std::sort(segments.begin(), segments.end());
    return segments;
}

TEST(PcgTerrainGraph, FlatUniformTerrainIsOneLeaf)
{
    const TerrainHeightfield heightfield = MakeHeightfield(
        16u,
        512.0f,
        1.0f,
        [](std::uint32_t, std::uint32_t) { return 12.0f; },
        [](std::uint32_t, std::uint32_t) { return TerrainBiome::Grassland; });

    const PcgTerrainGraph graph = BuildTerrainGraph(heightfield, PcgQuadtreeSettings{});
    ASSERT_EQ(graph.regions.size(), 1u);
    ASSERT_EQ(graph.leaves.size(), 1u);
    EXPECT_TRUE(graph.regions[0].IsLeaf());
    EXPECT_EQ(graph.regions[0].depth, 0u);
    EXPECT_EQ(graph.regions[0].stats.dominantBiome, TerrainBiome::Grassland);
    EXPECT_NEAR(graph.regions[0].stats.biomeEntropy, 0.0f, 1e-5f);
    EXPECT_NEAR(graph.regions[0].stats.waterFraction, 0.0f, 1e-5f);
    EXPECT_NEAR(graph.regions[0].stats.slopeMeanDegrees, 0.0f, 1e-3f);
    EXPECT_TRUE(graph.boundaries.empty());
    EXPECT_FLOAT_EQ(graph.halfSizeMeters, 256.0f);
}

TEST(PcgTerrainGraph, MaxDepthCapsSubdivision)
{
    const TerrainHeightfield heightfield = MakeHeightfield(
        16u,
        512.0f,
        0.0f,
        [](std::uint32_t x, std::uint32_t z) {
            return 10.0f + 5.0f * std::sin(static_cast<float>(x + z) * 1.7f);
        },
        [](std::uint32_t, std::uint32_t) { return TerrainBiome::Grassland; });

    PcgQuadtreeSettings settings{};
    settings.maxDepth = 3u;
    settings.minSizeMeters = 1.0f;
    settings.biomeEntropyThreshold = 0.0f;
    settings.heightRangeThresholdMeters = 0.0f;
    settings.slopeStdDevThresholdDegrees = 0.0f;

    const PcgTerrainGraph graph = BuildTerrainGraph(heightfield, settings);
    ASSERT_EQ(graph.leaves.size(), 64u);
    for (const std::uint32_t leafId : graph.leaves)
    {
        EXPECT_EQ(graph.regions[leafId].depth, 3u);
    }
    for (const PcgRegion& region : graph.regions)
    {
        EXPECT_LE(region.depth, settings.maxDepth);
    }
    EXPECT_FALSE(graph.boundaries.empty());
}

TEST(PcgTerrainGraph, TwoBiomeTerrainSplitsAlongTheBoundary)
{
    constexpr std::uint32_t kResolution = 16u;
    constexpr float kSize = 512.0f;
    const TerrainHeightfield heightfield = MakeHeightfield(
        kResolution,
        kSize,
        0.0f,
        [](std::uint32_t x, std::uint32_t z) {
            if (x < kResolution / 2u)
            {
                return 10.0f;
            }
            return 40.0f + 30.0f * static_cast<float>((x + z) & 1u);
        },
        [](std::uint32_t x, std::uint32_t) {
            return x < kResolution / 2u ? TerrainBiome::Grassland : TerrainBiome::Rock;
        });

    PcgQuadtreeSettings settings{};
    settings.maxDepth = 6u;
    settings.minSizeMeters = 8.0f;
    settings.biomeEntropyThreshold = 0.3f;
    settings.heightRangeThresholdMeters = 1.0f;
    settings.slopeStdDevThresholdDegrees = 1000.0f; // the cliff at x = 0 is not a slope signal

    const PcgTerrainGraph graph = BuildTerrainGraph(heightfield, settings);
    EXPECT_GT(graph.leaves.size(), 2u);

    // Every leaf's dominant biome matches the biome of its centre vertex.
    for (const std::uint32_t leafId : graph.leaves)
    {
        const PcgRegion& leaf = graph.regions[leafId];
        const std::uint32_t centerX = static_cast<std::uint32_t>(
            (leaf.center.x + kSize * 0.5f) / kSize * kResolution);
        const TerrainBiome expected = centerX < kResolution / 2u
                                          ? TerrainBiome::Grassland
                                          : TerrainBiome::Rock;
        EXPECT_EQ(leaf.stats.dominantBiome, expected) << "leaf " << leaf.id;
    }

    // The grassland/rock boundaries along x = 0 tile the whole terrain side exactly once.
    float grasslandRockLength = 0.0f;
    for (const PcgBoundary& boundary : graph.boundaries)
    {
        const TerrainBiome biomeA = graph.regions[boundary.regionA].stats.dominantBiome;
        const TerrainBiome biomeB = graph.regions[boundary.regionB].stats.dominantBiome;
        if (biomeA != biomeB)
        {
            EXPECT_NEAR(boundary.from.x, 0.0f, 1e-3f);
            EXPECT_NEAR(boundary.to.x, 0.0f, 1e-3f);
            grasslandRockLength += boundary.lengthMeters;
        }
    }
    EXPECT_NEAR(grasslandRockLength, kSize, 1e-3f);
}

TEST(PcgTerrainGraph, TjunctionSegmentsTileTheCoarseLeafSide)
{
    constexpr std::uint32_t kResolution = 16u;
    constexpr float kSize = 512.0f;
    const TerrainHeightfield heightfield = MakeHeightfield(
        kResolution,
        kSize,
        0.0f,
        [](std::uint32_t x, std::uint32_t z) {
            if (x < kResolution / 2u)
            {
                return 10.0f;
            }
            return 40.0f + 30.0f * static_cast<float>((x + z) & 1u);
        },
        [](std::uint32_t x, std::uint32_t) {
            return x < kResolution / 2u ? TerrainBiome::Grassland : TerrainBiome::Rock;
        });

    PcgQuadtreeSettings settings{};
    settings.maxDepth = 6u;
    settings.minSizeMeters = 8.0f;
    settings.biomeEntropyThreshold = 0.3f;
    settings.heightRangeThresholdMeters = 1.0f;
    settings.slopeStdDevThresholdDegrees = 1000.0f; // the cliff at x = 0 is not a slope signal

    const PcgTerrainGraph graph = BuildTerrainGraph(heightfield, settings);

    // The uniform grassland half becomes two coarse leaves; each is touched along its whole east
    // side by a run of finer rock leaves (T-junctions).
    std::vector<std::uint32_t> grasslandLeaves{};
    for (const std::uint32_t leafId : graph.leaves)
    {
        const PcgRegion& leaf = graph.regions[leafId];
        if (leaf.center.x + leaf.halfSizeMeters <= 0.0f)
        {
            grasslandLeaves.push_back(leafId);
        }
    }
    ASSERT_EQ(grasslandLeaves.size(), 2u);

    for (const std::uint32_t leafId : grasslandLeaves)
    {
        const std::vector<std::pair<float, float>> segments = SegmentsForRegion(graph, leafId);
        EXPECT_FALSE(segments.empty());
        const float expectedStart = graph.regions[leafId].center.y - graph.regions[leafId].halfSizeMeters;
        const float expectedEnd = graph.regions[leafId].center.y + graph.regions[leafId].halfSizeMeters;

        float cursor = expectedStart;
        for (const auto& segment : segments)
        {
            EXPECT_NEAR(segment.first, cursor, 1e-3f) << "leaf " << leafId;
            cursor = segment.second;
        }
        EXPECT_NEAR(cursor, expectedEnd, 1e-3f) << "leaf " << leafId;
    }
}

TEST(PcgTerrainGraph, WaterFractionSeparatesShoreline)
{
    constexpr std::uint32_t kResolution = 16u;
    constexpr float kSize = 512.0f;
    const TerrainHeightfield heightfield = MakeHeightfield(
        kResolution,
        kSize,
        30.0f,
        [](std::uint32_t x, std::uint32_t) { return x < kResolution / 2u ? 5.0f : 40.0f; },
        [](std::uint32_t x, std::uint32_t) {
            return x < kResolution / 2u ? TerrainBiome::Water : TerrainBiome::Grassland;
        });

    PcgQuadtreeSettings settings{};
    settings.maxDepth = 6u;
    settings.minSizeMeters = 8.0f;
    settings.biomeEntropyThreshold = 0.3f;
    settings.heightRangeThresholdMeters = 1.0f;
    settings.slopeStdDevThresholdDegrees = 1000.0f; // the shelf at x = 0 is not a slope signal

    const PcgTerrainGraph graph = BuildTerrainGraph(heightfield, settings);

    // Weighted water coverage must match the heightfield: half the terrain is below water.
    double waterArea = 0.0;
    const double terrainArea = static_cast<double>(kSize) * kSize;
    float maxMixedSideMeters = 0.0f;
    for (const std::uint32_t leafId : graph.leaves)
    {
        const PcgRegion& leaf = graph.regions[leafId];
        const double side = 2.0 * leaf.halfSizeMeters;
        waterArea += leaf.stats.waterFraction * side * side;
        EXPECT_GE(leaf.stats.waterFraction, 0.0f);
        EXPECT_LE(leaf.stats.waterFraction, 1.0f);
        if (leaf.stats.waterFraction > 0.001f && leaf.stats.waterFraction < 0.999f)
        {
            maxMixedSideMeters = std::max(maxMixedSideMeters, leaf.halfSizeMeters * 2.0f);
        }
    }
    EXPECT_NEAR(waterArea, terrainArea * 0.5, terrainArea * 0.02);
    // The shoreline must refine into small leaves rather than stay one giant mixed region.
    EXPECT_LE(maxMixedSideMeters, 64.0f);

    // Leaves away from the shoreline are uniformly wet or dry; the split lines follow the
    // shoreline, so only a tolerance band around it may mix.
    for (const std::uint32_t leafId : graph.leaves)
    {
        const PcgRegion& leaf = graph.regions[leafId];
        if (leaf.stats.waterFraction >= 0.95f)
        {
            EXPECT_LE(leaf.stats.heightMinMeters, 30.0f);
        }
        else if (leaf.stats.waterFraction <= 0.05f)
        {
            EXPECT_GT(leaf.stats.heightMinMeters, 30.0f);
        }
    }
}

TEST(PcgTerrainGraph, IsDeterministic)
{
    const TerrainHeightfield heightfield = MakeHeightfield(
        16u,
        512.0f,
        20.0f,
        [](std::uint32_t x, std::uint32_t z) {
            return 30.0f + 12.0f * std::sin(static_cast<float>(x) * 0.9f + static_cast<float>(z) * 1.3f);
        },
        [](std::uint32_t x, std::uint32_t z) {
            return (x + z) % 7u == 0u ? TerrainBiome::Snow : TerrainBiome::Forest;
        });

    const PcgTerrainGraph first = BuildTerrainGraph(heightfield, PcgQuadtreeSettings{});
    const PcgTerrainGraph second = BuildTerrainGraph(heightfield, PcgQuadtreeSettings{});

    ASSERT_EQ(first.regions.size(), second.regions.size());
    ASSERT_EQ(first.boundaries.size(), second.boundaries.size());
    for (std::size_t index = 0; index < first.regions.size(); ++index)
    {
        const PcgRegion& a = first.regions[index];
        const PcgRegion& b = second.regions[index];
        EXPECT_EQ(a.id, b.id);
        EXPECT_EQ(a.depth, b.depth);
        EXPECT_FLOAT_EQ(a.center.x, b.center.x);
        EXPECT_FLOAT_EQ(a.center.y, b.center.y);
        EXPECT_FLOAT_EQ(a.halfSizeMeters, b.halfSizeMeters);
        EXPECT_EQ(a.children, b.children);
        EXPECT_EQ(a.stats.dominantBiome, b.stats.dominantBiome);
        EXPECT_FLOAT_EQ(a.stats.biomeEntropy, b.stats.biomeEntropy);
        EXPECT_FLOAT_EQ(a.stats.heightMinMeters, b.stats.heightMinMeters);
        EXPECT_FLOAT_EQ(a.stats.waterFraction, b.stats.waterFraction);
    }
    for (std::size_t index = 0; index < first.boundaries.size(); ++index)
    {
        const PcgBoundary& a = first.boundaries[index];
        const PcgBoundary& b = second.boundaries[index];
        EXPECT_EQ(a.regionA, b.regionA);
        EXPECT_EQ(a.regionB, b.regionB);
        EXPECT_FLOAT_EQ(a.from.x, b.from.x);
        EXPECT_FLOAT_EQ(a.to.y, b.to.y);
        EXPECT_FLOAT_EQ(a.lengthMeters, b.lengthMeters);
    }
}

} // namespace
} // namespace mukki
