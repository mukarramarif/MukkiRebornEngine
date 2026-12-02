#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include <glm/vec2.hpp>

#include "Terrain/TerrainTypes.h"

namespace mukki
{

inline constexpr std::uint32_t kInvalidPcgRegion = 0xFFFFFFFFu;

// Adaptive quadtree subdivision parameters. A region splits when its sampled terrain statistics
// exceed the thresholds (heterogeneous terrain gets finer leaves), bounded by the depth and size
// limits.
struct PcgQuadtreeSettings
{
    // Depth cap. Sized generously so `minSizeMeters` (not the depth) usually stops the split; the
    // terrain heightfield resolution bounds the leaf size from below anyway.
    std::uint32_t maxDepth = 10;
    // Regions with a side shorter than this never split, even if they are heterogeneous.
    float minSizeMeters = 32.0f;
    float biomeEntropyThreshold = 0.30f;
    float heightRangeThresholdMeters = 35.0f;
    float slopeStdDevThresholdDegrees = 8.0f;
    // Terrain samples per axis used to derive the per-region statistics.
    std::uint32_t sampleGrid = 8;
};

// Terrain statistics sampled over one quadtree region. All heights are metres, slopes degrees.
struct PcgRegionStats
{
    TerrainBiome dominantBiome = TerrainBiome::Grassland;
    std::array<float, kTerrainBiomeCount> biomeFractions{};
    float biomeEntropy = 0.0f;
    float heightMinMeters = 0.0f;
    float heightMaxMeters = 0.0f;
    float heightMeanMeters = 0.0f;
    float heightStdDevMeters = 0.0f;
    float slopeMeanDegrees = 0.0f;
    float slopeMaxDegrees = 0.0f;
    float slopeStdDevDegrees = 0.0f;
    float moistureMean = 0.0f;
    // Fraction of the sampled surface at or below the terrain water level.
    float waterFraction = 0.0f;
};

struct PcgRegion
{
    std::uint32_t id = kInvalidPcgRegion;
    std::uint32_t depth = 0;
    glm::vec2 center{0.0f}; // XZ, metres
    float halfSizeMeters = 0.0f;
    PcgRegionStats stats{};
    std::array<std::uint32_t, 4> children{
        kInvalidPcgRegion,
        kInvalidPcgRegion,
        kInvalidPcgRegion,
        kInvalidPcgRegion};

    [[nodiscard]] bool IsLeaf() const { return children[0] == kInvalidPcgRegion; }
};

// Shared edge segment between two adjacent leaves. T-junctions (a coarse leaf touching several
// finer leaves) produce one boundary per touching pair, so the segments of a side always tile it
// exactly.
struct PcgBoundary
{
    std::uint32_t regionA = kInvalidPcgRegion;
    std::uint32_t regionB = kInvalidPcgRegion;
    glm::vec2 from{0.0f}; // XZ segment in metres
    glm::vec2 to{0.0f};
    float lengthMeters = 0.0f;
};

struct PcgTerrainGraph
{
    std::vector<PcgRegion> regions{};
    std::vector<PcgBoundary> boundaries{};
    std::vector<std::uint32_t> leaves{};
    PcgQuadtreeSettings settings{};
    // Half side of the terrain footprint the graph covers (XZ, metres).
    float halfSizeMeters = 0.0f;
};

// Builds the adaptive quadtree patch graph over a generated heightfield. Deterministic for a
// given heightfield and settings. Returns an empty graph (no regions) for an empty heightfield.
[[nodiscard]] PcgTerrainGraph BuildTerrainGraph(
    const TerrainHeightfield& heightfield,
    const PcgQuadtreeSettings& settings);

} // namespace mukki
