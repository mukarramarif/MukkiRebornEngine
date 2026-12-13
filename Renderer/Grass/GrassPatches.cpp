#include "Renderer/Grass/GrassPatches.h"

#include "Terrain/TerrainGenerator.h"

#include <algorithm>
#include <cmath>

#include <glm/geometric.hpp>

namespace mukki
{
namespace
{

std::uint64_t MixBits(std::uint64_t value)
{
    value += 0x9e3779b97f4a7c15ull;
    value = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9ull;
    value = (value ^ (value >> 27)) * 0x94d049bb133111ebull;
    return value ^ (value >> 31);
}

float RandomFloat(std::uint64_t& state)
{
    state = MixBits(state);
    return static_cast<float>(state >> 40) * (1.0f / 16777216.0f);
}

bool IsMeadowBiome(TerrainBiome biome)
{
    return biome == TerrainBiome::Grassland || biome == TerrainBiome::Forest;
}

} // namespace

std::size_t BuildGrassPatches(
    const TerrainHeightfield& heightfield,
    const GrassSettings& settings,
    std::vector<GpuGrassPatch>& outPatches)
{
    outPatches.clear();
    if (heightfield.Empty() || heightfield.resolution == 0u)
    {
        return 0;
    }

    const float spacing = std::max(settings.patchSpacingMeters, 0.25f);
    const float radius = std::clamp(settings.patchRadiusMeters, 0.1f, spacing * 1.5f);
    const float coverage = std::max(settings.coverageRadiusMeters, spacing);
    const int halfCells = std::max(1, static_cast<int>(coverage / spacing));
    const float slopeLimit = std::clamp(settings.slopeLimitDegrees, 0.0f, 89.0f);
    const float minNormalY = std::cos(slopeLimit * 3.14159265358979323846f / 180.0f);
    const float waterLevel = heightfield.waterLevelMeters + 0.05f;
    const float size = heightfield.settings.sizeMeters;
    const float halfSize = size * 0.5f;
    const float resolution = static_cast<float>(heightfield.resolution);
    const int maxVertex = static_cast<int>(heightfield.resolution);
    const std::uint32_t side = heightfield.SideVertices();
    const bool hasNormals = heightfield.normals.size() >= static_cast<std::size_t>(side) * side;
    const bool hasBiomes = heightfield.biomes.size() >= static_cast<std::size_t>(side) * side;

    std::uint64_t state = MixBits(settings.seed);

    const std::size_t gridSide = static_cast<std::size_t>(2 * halfCells + 1);
    outPatches.reserve(gridSide * gridSide);

    for (int iz = -halfCells; iz <= halfCells; ++iz)
    {
        for (int ix = -halfCells; ix <= halfCells; ++ix)
        {
            // Jitter the centre inside its cell so the blades do not form a visible grid.
            const float jitterX = (RandomFloat(state) - 0.5f) * spacing * 0.5f;
            const float jitterZ = (RandomFloat(state) - 0.5f) * spacing * 0.5f;
            const glm::vec2 xz{
                static_cast<float>(ix) * spacing + jitterX,
                static_cast<float>(iz) * spacing + jitterZ};

            float height = 0.0f;
            if (!SampleTerrainHeight(heightfield, xz, height))
            {
                continue;
            }
            if (height <= waterLevel)
            {
                continue;
            }

            // Nearest heightfield vertex drives the normal and biome filter; the height itself is
            // bilinear so patch bases sit exactly on the rendered surface.
            const int gx = std::clamp(
                static_cast<int>(std::lround((xz.x + halfSize) / size * resolution)),
                0,
                maxVertex);
            const int gz = std::clamp(
                static_cast<int>(std::lround((xz.y + halfSize) / size * resolution)),
                0,
                maxVertex);
            const std::size_t vertexIndex =
                static_cast<std::size_t>(gz) * side + static_cast<std::size_t>(gx);

            glm::vec3 normal{0.0f, 1.0f, 0.0f};
            if (hasNormals)
            {
                normal = heightfield.normals[vertexIndex];
                const float length = glm::length(normal);
                normal = length > 0.0f ? normal / length : glm::vec3{0.0f, 1.0f, 0.0f};
            }
            if (normal.y < minNormalY)
            {
                continue;
            }
            if (hasBiomes && !IsMeadowBiome(heightfield.biomes[vertexIndex]))
            {
                continue;
            }

            GpuGrassPatch patch{};
            const float heightVariation = 0.8f + 0.4f * RandomFloat(state);
            patch.positionHeight = glm::vec4{
                xz.x,
                height,
                xz.y,
                settings.bladeHeightMeters * heightVariation};
            patch.normalRadius = glm::vec4{normal, radius};
            patch.directionSeed = glm::vec4{
                6.28318530718f * RandomFloat(state),
                RandomFloat(state),
                0.0f,
                0.0f};
            outPatches.push_back(patch);
        }
    }

    return outPatches.size();
}

} // namespace mukki
