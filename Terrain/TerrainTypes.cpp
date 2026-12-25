#include "Terrain/TerrainTypes.h"

#include <algorithm>
#include <cmath>

namespace mukki
{

const char* TerrainBiomeName(TerrainBiome biome)
{
    switch (biome)
    {
    case TerrainBiome::Water:
        return "water";
    case TerrainBiome::Beach:
        return "beach";
    case TerrainBiome::Grassland:
        return "grassland";
    case TerrainBiome::Forest:
        return "forest";
    case TerrainBiome::Rock:
        return "rock";
    case TerrainBiome::Snow:
        return "snow";
    }
    return "grassland";
}

std::uint32_t TerrainLodForDistance(
    float distanceMeters,
    const TerrainLodSettings& settings,
    std::uint32_t currentLod,
    float hysteresis)
{
    const std::uint32_t lodCount = std::clamp(settings.lodCount, 1u, kMaxTerrainLods);
    const float baseDistance = std::max(settings.distanceMeters, 1.0f);
    const float distanceScale = std::max(settings.distanceScale, 1.01f);
    const float distance = std::max(distanceMeters, 0.0f);
    const float margin = std::clamp(hysteresis, 0.0f, 0.5f);
    currentLod = std::min(currentLod, lodCount - 1u);

    // Distance at which `lod` hands over to `lod + 1`.
    const auto lodStartDistance = [baseDistance, distanceScale](std::uint32_t lod) {
        return baseDistance * std::pow(distanceScale, static_cast<float>(lod));
    };

    std::uint32_t target = 0;
    float threshold = lodStartDistance(0);
    while (target + 1u < lodCount && distance >= threshold)
    {
        ++target;
        threshold = lodStartDistance(target);
    }

    if (target > currentLod)
    {
        // Only coarsen once the camera has clearly crossed out of the current LOD band.
        if (distance < lodStartDistance(currentLod) * (1.0f + margin))
        {
            return currentLod;
        }
    }
    else if (target < currentLod)
    {
        // Only refine once the camera has clearly entered the finer band.
        if (distance > lodStartDistance(currentLod - 1u) * (1.0f - margin))
        {
            return currentLod;
        }
    }

    return target;
}

} // namespace mukki
