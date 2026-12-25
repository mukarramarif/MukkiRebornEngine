#pragma once

#include <cstdint>
#include <span>

#include "Assets/ModelLoader.h"

namespace mukki
{

// Builds a simplified static LOD of `source` for streaming props and landmarks. Each primitive is
// reduced with meshoptimizer's `meshopt_simplify` to `ratio` of its triangle count (clamped per
// primitive) and compacted to only the vertices the simplification kept. `source` is expected to be
// a merged static model (one primitive per material) so the LOD shares the base model's material
// indices; the output leaves materials/images/textures empty and marks the primitives raster-only
// (`rayTracing = false`) so only LOD 0 enters the ray tracing scene. `targetError` bounds the
// tolerated shape error (relative to the mesh extent); higher values simplify more aggressively.
// Returns false when the source has no geometry or nothing survived simplification.
[[nodiscard]] bool BuildModelLod(
    const GltfModel& source,
    float ratio,
    GltfModel& out,
    float targetError = 0.02f);

// Picks the active static LOD for a camera distance. `distancesMeters[i]` is the distance at which
// LOD i+1 becomes active; the LOD count is `distancesMeters.size() + 1`. `hysteresis` biases the
// thresholds of LODs at or below `currentLod` so an instance does not flicker at a threshold.
[[nodiscard]] std::uint32_t StaticLodForDistance(
    float distanceMeters,
    std::span<const float> distancesMeters,
    std::uint32_t currentLod = 0,
    float hysteresis = 0.15f);

} // namespace mukki
