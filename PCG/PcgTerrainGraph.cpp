#include "PCG/PcgTerrainGraph.h"

#include "Utilities/Assert.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include <glm/common.hpp>

namespace mukki
{
namespace
{

constexpr float kDegreesPerRadian = 57.29577951308232f;

float BiomeEntropy(const std::array<float, kTerrainBiomeCount>& fractions)
{
    float entropy = 0.0f;
    for (const float fraction : fractions)
    {
        if (fraction > 0.0f)
        {
            entropy -= fraction * std::log2(fraction);
        }
    }
    return entropy;
}

PcgQuadtreeSettings SanitizeSettings(const PcgQuadtreeSettings& source)
{
    PcgQuadtreeSettings settings = source;
    settings.maxDepth = std::clamp(settings.maxDepth, 1u, 12u);
    settings.minSizeMeters = std::max(settings.minSizeMeters, 0.01f);
    settings.biomeEntropyThreshold = std::max(settings.biomeEntropyThreshold, 0.0f);
    settings.heightRangeThresholdMeters = std::max(settings.heightRangeThresholdMeters, 0.0f);
    settings.slopeStdDevThresholdDegrees =
        std::max(settings.slopeStdDevThresholdDegrees, 0.0f);
    settings.sampleGrid = std::clamp(settings.sampleGrid, 2u, 32u);
    return settings;
}

// Nearest-grid surface query: heights, biome, moisture and normal are stored per heightfield
// vertex. Sampling at the containing cell keeps region statistics aligned with the grid, so a
// cliff or biome boundary on a cell edge never contaminates the leaf on the other side through
// bilinear interpolation.
void SampleTerrainVertex(
    const TerrainHeightfield& heightfield,
    const glm::vec2& worldXz,
    float& outHeight,
    TerrainBiome& outBiome,
    float& outMoisture,
    glm::vec3& outNormal)
{
    const float halfSize = heightfield.settings.sizeMeters * 0.5f;
    const float resolutionFloat = static_cast<float>(heightfield.resolution);
    const float normalizedX = std::clamp((worldXz.x + halfSize) / heightfield.settings.sizeMeters, 0.0f, 1.0f);
    const float normalizedZ = std::clamp((worldXz.y + halfSize) / heightfield.settings.sizeMeters, 0.0f, 1.0f);
    // Floor to the containing grid cell: nearest-vertex rounding would smear biome and normal
    // boundaries by half a cell, shifting region statistics at biome edges.
    const std::uint32_t gridX = static_cast<std::uint32_t>(normalizedX * resolutionFloat);
    const std::uint32_t gridZ = static_cast<std::uint32_t>(normalizedZ * resolutionFloat);
    const std::size_t index = heightfield.Index(
        std::min(gridX, heightfield.resolution),
        std::min(gridZ, heightfield.resolution));

    const std::size_t vertexCount = heightfield.VertexCount();
    outHeight = heightfield.heights[index];
    outBiome = heightfield.biomes.size() == vertexCount
                   ? heightfield.biomes[index]
                   : TerrainBiome::Grassland;
    outMoisture = heightfield.moisture.size() == vertexCount ? heightfield.moisture[index] : 0.5f;
    outNormal = heightfield.normals.size() == vertexCount
                    ? heightfield.normals[index]
                    : glm::vec3{0.0f, 1.0f, 0.0f};
}

PcgRegionStats SampleRegionStats(
    const TerrainHeightfield& heightfield,
    const glm::vec2& center,
    float halfSizeMeters,
    std::uint32_t sampleGrid)
{
    PcgRegionStats stats{};
    const float cellSize = 2.0f * halfSizeMeters / static_cast<float>(sampleGrid);
    const float offset = -halfSizeMeters + cellSize * 0.5f;

    std::array<std::uint32_t, kTerrainBiomeCount> biomeCounts{};
    float heightMin = std::numeric_limits<float>::max();
    float heightMax = std::numeric_limits<float>::lowest();
    double heightSum = 0.0;
    double heightSquareSum = 0.0;
    double slopeSum = 0.0;
    double slopeSquareSum = 0.0;
    float slopeMax = 0.0f;
    double moistureSum = 0.0;
    std::uint32_t sampleCount = 0;
    std::uint32_t waterSamples = 0;

    for (std::uint32_t iz = 0; iz < sampleGrid; ++iz)
    {
        for (std::uint32_t ix = 0; ix < sampleGrid; ++ix)
        {
            const glm::vec2 worldXz{
                center.x + offset + static_cast<float>(ix) * cellSize,
                center.y + offset + static_cast<float>(iz) * cellSize};

            float heightMeters = 0.0f;
            TerrainBiome biome = TerrainBiome::Grassland;
            float moisture = 0.5f;
            glm::vec3 normal{0.0f, 1.0f, 0.0f};
            SampleTerrainVertex(heightfield, worldXz, heightMeters, biome, moisture, normal);

            ++sampleCount;
            heightMin = std::min(heightMin, heightMeters);
            heightMax = std::max(heightMax, heightMeters);
            heightSum += static_cast<double>(heightMeters);
            heightSquareSum += static_cast<double>(heightMeters) * heightMeters;

            const float slopeDegrees =
                std::acos(std::clamp(normal.y, -1.0f, 1.0f)) * kDegreesPerRadian;
            slopeSum += slopeDegrees;
            slopeSquareSum += static_cast<double>(slopeDegrees) * slopeDegrees;
            slopeMax = std::max(slopeMax, slopeDegrees);
            moistureSum += moisture;

            if (heightMeters <= heightfield.waterLevelMeters)
            {
                ++waterSamples;
            }
            ++biomeCounts[static_cast<std::size_t>(biome)];
        }
    }

    if (sampleCount == 0)
    {
        return stats;
    }

    const float inverseCount = 1.0f / static_cast<float>(sampleCount);
    for (std::uint32_t biome = 0; biome < kTerrainBiomeCount; ++biome)
    {
        stats.biomeFractions[biome] =
            static_cast<float>(biomeCounts[biome]) * inverseCount;
    }
    stats.biomeEntropy = BiomeEntropy(stats.biomeFractions);
    stats.dominantBiome = TerrainBiome::Grassland;
    for (std::uint32_t biome = 0; biome < kTerrainBiomeCount; ++biome)
    {
        if (biomeCounts[biome] >= biomeCounts[static_cast<std::size_t>(stats.dominantBiome)])
        {
            stats.dominantBiome = static_cast<TerrainBiome>(biome);
        }
    }

    const float heightMean = static_cast<float>(heightSum * inverseCount);
    const float slopeMean = static_cast<float>(slopeSum * inverseCount);
    stats.heightMinMeters = heightMin;
    stats.heightMaxMeters = heightMax;
    stats.heightMeanMeters = heightMean;
    stats.heightStdDevMeters = std::sqrt(
        std::max(0.0f, static_cast<float>(heightSquareSum * inverseCount) - heightMean * heightMean));
    stats.slopeMeanDegrees = slopeMean;
    stats.slopeMaxDegrees = slopeMax;
    stats.slopeStdDevDegrees = std::sqrt(
        std::max(0.0f, static_cast<float>(slopeSquareSum * inverseCount) - slopeMean * slopeMean));
    stats.moistureMean = static_cast<float>(moistureSum * inverseCount);
    stats.waterFraction = static_cast<float>(waterSamples) * inverseCount;
    return stats;
}

// Regions subdivide children in fixed order (NW, NE, SW, SE) so ids and trees are deterministic.
constexpr std::array<glm::vec2, 4> kChildOffsets{
    glm::vec2{-1.0f, -1.0f},
    glm::vec2{1.0f, -1.0f},
    glm::vec2{-1.0f, 1.0f},
    glm::vec2{1.0f, 1.0f}};

class QuadtreeBuilder
{
public:
    QuadtreeBuilder(const TerrainHeightfield& heightfield, const PcgQuadtreeSettings& settings)
        : m_heightfield(heightfield)
        , m_settings(settings)
        , m_halfSizeMeters(heightfield.settings.sizeMeters * 0.5f)
    {
    }

    [[nodiscard]] PcgTerrainGraph Build()
    {
        PcgTerrainGraph graph{};
        graph.settings = m_settings;
        graph.halfSizeMeters = m_halfSizeMeters;
        const std::size_t reserve =
            1u << std::min(m_settings.maxDepth * 2u, 14u);
        graph.regions.reserve(reserve);

        BuildRegion(graph, glm::vec2{0.0f}, m_halfSizeMeters, 0);

        for (std::size_t index = 0; index < graph.regions.size(); ++index)
        {
            if (graph.regions[index].IsLeaf())
            {
                graph.leaves.push_back(static_cast<std::uint32_t>(index));
            }
        }
        std::sort(graph.leaves.begin(), graph.leaves.end());

        CollectBoundaries(graph);
        std::sort(
            graph.boundaries.begin(),
            graph.boundaries.end(),
            [](const PcgBoundary& left, const PcgBoundary& right) {
                if (left.regionA != right.regionA)
                {
                    return left.regionA < right.regionA;
                }
                if (left.regionB != right.regionB)
                {
                    return left.regionB < right.regionB;
                }
                return left.lengthMeters > right.lengthMeters;
            });
        return graph;
    }

private:
    bool ShouldSplit(const PcgRegionStats& stats, std::uint32_t depth, float halfSizeMeters) const
    {
        if (depth >= m_settings.maxDepth)
        {
            return false;
        }
        if (halfSizeMeters * 2.0f < m_settings.minSizeMeters)
        {
            return false;
        }
        // Water margins need fine leaves so the shoreline is placement-accurate.
        if (stats.waterFraction > 0.001f && stats.waterFraction < 0.999f)
        {
            return true;
        }
        if (stats.biomeEntropy > m_settings.biomeEntropyThreshold)
        {
            return true;
        }
        if (stats.heightMaxMeters - stats.heightMinMeters > m_settings.heightRangeThresholdMeters)
        {
            return true;
        }
        return stats.slopeStdDevDegrees > m_settings.slopeStdDevThresholdDegrees;
    }

    std::uint32_t BuildRegion(PcgTerrainGraph& graph, const glm::vec2& center, float halfSizeMeters, std::uint32_t depth)
    {
        PcgRegion region{};
        region.id = static_cast<std::uint32_t>(graph.regions.size());
        region.depth = depth;
        region.center = center;
        region.halfSizeMeters = halfSizeMeters;
        region.stats = SampleRegionStats(m_heightfield, center, halfSizeMeters, m_settings.sampleGrid);
        graph.regions.push_back(region);
        const std::uint32_t id = region.id;

        if (!ShouldSplit(region.stats, depth, halfSizeMeters))
        {
            return id;
        }

        const float childHalfSize = halfSizeMeters * 0.5f;
        for (std::uint32_t child = 0; child < 4u; ++child)
        {
            graph.regions[id].children[child] = BuildRegion(
                graph,
                center + kChildOffsets[child] * childHalfSize,
                childHalfSize,
                depth + 1u);
        }
        return id;
    }

    // Returns the leaf region containing `point`, or kInvalidPcgRegion outside the terrain.
    std::uint32_t FindLeaf(const PcgTerrainGraph& graph, const glm::vec2& point) const
    {
        if (std::abs(point.x) >= m_halfSizeMeters || std::abs(point.y) >= m_halfSizeMeters)
        {
            return kInvalidPcgRegion;
        }

        std::uint32_t id = 0;
        while (!graph.regions[id].IsLeaf())
        {
            const PcgRegion& region = graph.regions[id];
            const std::uint32_t childIndex =
                (point.x >= region.center.x ? 1u : 0u) + (point.y >= region.center.y ? 2u : 0u);
            id = region.children[childIndex];
        }
        return id;
    }

    // Emits the boundaries along one side of `leaf`. North and East sides are emitted for every
    // leaf, which covers each adjacency pair exactly once (the neighbour's matching South/West
    // side is skipped).
    void WalkSide(PcgTerrainGraph& graph, const PcgRegion& leaf, bool northSide) const
    {
        const float queryEpsilon = m_halfSizeMeters * 1.0e-6f;
        const float sideX = leaf.center.x + (northSide ? 0.0f : leaf.halfSizeMeters);
        const float sideZ = leaf.center.y + (northSide ? leaf.halfSizeMeters : 0.0f);
        const float minCoord = (northSide ? leaf.center.x : leaf.center.y) - leaf.halfSizeMeters;
        const float maxCoord = (northSide ? leaf.center.x : leaf.center.y) + leaf.halfSizeMeters;

        float coordinate = minCoord;
        while (coordinate < maxCoord)
        {
            const glm::vec2 query = northSide
                                        ? glm::vec2{coordinate + queryEpsilon, sideZ + queryEpsilon}
                                        : glm::vec2{sideX + queryEpsilon, coordinate + queryEpsilon};
            const std::uint32_t neighborId = FindLeaf(graph, query);
            if (neighborId == kInvalidPcgRegion)
            {
                break;
            }

            const PcgRegion& neighbor = graph.regions[neighborId];
            const float neighborMax = (northSide ? neighbor.center.x : neighbor.center.y) +
                                      neighbor.halfSizeMeters;
            const float end = std::min(neighborMax, maxCoord);
            if (end <= coordinate)
            {
                // Degenerate segment (the neighbor only touches at the corner); advance safely.
                coordinate = std::min(neighborMax, maxCoord) + queryEpsilon;
                continue;
            }

            PcgBoundary boundary{};
            boundary.regionA = leaf.id;
            boundary.regionB = neighborId;
            boundary.from = northSide ? glm::vec2{coordinate, sideZ} : glm::vec2{sideX, coordinate};
            boundary.to = northSide ? glm::vec2{end, sideZ} : glm::vec2{sideX, end};
            boundary.lengthMeters = end - coordinate;
            graph.boundaries.push_back(boundary);
            coordinate = end;
        }
    }

    void CollectBoundaries(PcgTerrainGraph& graph) const
    {
        for (const std::uint32_t leafId : graph.leaves)
        {
            const PcgRegion& leaf = graph.regions[leafId];
            WalkSide(graph, leaf, true);
            WalkSide(graph, leaf, false);
        }
    }

    const TerrainHeightfield& m_heightfield;
    PcgQuadtreeSettings m_settings;
    float m_halfSizeMeters = 0.0f;
};

} // namespace

PcgTerrainGraph BuildTerrainGraph(
    const TerrainHeightfield& heightfield,
    const PcgQuadtreeSettings& settings)
{
    PcgTerrainGraph graph{};
    if (heightfield.Empty() || heightfield.resolution == 0u)
    {
        return graph;
    }

    QuadtreeBuilder builder{heightfield, SanitizeSettings(settings)};
    return builder.Build();
}

} // namespace mukki
