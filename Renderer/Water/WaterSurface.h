#pragma once

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include "Renderer/Water/WaterSettings.h"

namespace mukki
{

struct TerrainHeightfield;

// World-space water level for a generated terrain heightfield. Honours the settings override;
// otherwise returns the heightfield water level plus `surfaceOffsetMeters` (lake beds are flattened
// to the water level by the terrain generator).
[[nodiscard]] float TerrainWaterLevel(
    const TerrainHeightfield& heightfield,
    const WaterSettings& settings);

// World-space XZ footprint of the terrain (axis aligned, metres). Terrain meshes are centered on
// the origin, so this is the square [-size/2, +size/2] the water surface covers.
[[nodiscard]] void TerrainWaterBounds(
    const TerrainHeightfield& heightfield,
    glm::vec2& outMin,
    glm::vec2& outMax);

// Analytic sum of seven wind-spread sine waves with deep-water dispersion plus a wind-advected
// fbm swell. Deterministic in (position, time) and shared by the surface shading and the CPU
// tests; the shader mirrors this in `water.slang`.
[[nodiscard]] float EvaluateWaterWaveHeight(
    const glm::vec2& positionXz,
    float time,
    const WaterSettings& settings);

// Unit world-space normal (Y up) from the analytic partial derivatives of
// EvaluateWaterWaveHeight (including the fbm swell gradient) plus the Gerstner-style choppiness
// crest sharpening. The animated fbm detail-normal layer lives in the shader.
[[nodiscard]] glm::vec3 EvaluateWaterWaveNormal(
    const glm::vec2& positionXz,
    float time,
    const WaterSettings& settings);

// 0 while the surface is rolling, rising toward 1 where a crest is compressing/breaking (the
// shader gates foam on this factor so foam only forms on crashing waves).
[[nodiscard]] float EvaluateWaterWaveBreaking(
    const glm::vec2& positionXz,
    float time,
    const WaterSettings& settings);

// Snell's law refraction. `eta` is the ratio n1 / n2 of the incident to the transmitted medium
// (e.g. 1.0f / 1.333f entering water). Both inputs are expected to be normalised; the incident
// vector points in the direction of travel. Returns the reflected direction on total internal
// reflection.
[[nodiscard]] glm::vec3 RefractDirection(
    const glm::vec3& incident,
    const glm::vec3& normal,
    float eta);

} // namespace mukki
