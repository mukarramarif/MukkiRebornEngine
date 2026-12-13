#pragma once

#include <cstddef>
#include <vector>

#include "Renderer/Grass/GrassSettings.h"
#include "Terrain/TerrainTypes.h"

namespace mukki
{

// Builds the deterministic grass patch grid for a terrain heightfield. Patches are scattered on a
// regular grid over `GrassSettings::coverageRadiusMeters`, jittered per cell, and skipped when they
// fall into water, on slopes steeper than `slopeLimitDegrees` or outside the grassland/forest
// biomes. Returns the number of patches written to `outPatches`.
std::size_t BuildGrassPatches(
    const TerrainHeightfield& heightfield,
    const GrassSettings& settings,
    std::vector<GpuGrassPatch>& outPatches);

} // namespace mukki
